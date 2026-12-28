#include "window_shim.h"

#include <math.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(__APPLE__)
#import <AppKit/AppKit.h>
#import <CoreGraphics/CoreGraphics.h>
#import <Foundation/Foundation.h>
#import <QuartzCore/QuartzCore.h>
#include <dns_sd.h>
#include <poll.h>
#include <pthread.h>
#include <time.h>
#endif

#define BS_WIN_ERR_BUF_SIZE 512u
#define BS_WIN_MAX_PUMP 64u

static _Thread_local char g_last_error[BS_WIN_ERR_BUF_SIZE];
static _Thread_local size_t g_last_error_len = 0u;

static void bs_win_clear_error(void) {
    g_last_error[0] = '\0';
    g_last_error_len = 0u;
}

static void bs_win_set_error(const char *fmt, ...) {
    va_list args;
    va_start(args, fmt);
    int n = vsnprintf(g_last_error, sizeof(g_last_error), fmt, args);
    va_end(args);
    if (n <= 0) {
        g_last_error[0] = '\0';
        g_last_error_len = 0u;
    } else if ((size_t)n >= sizeof(g_last_error)) {
        g_last_error_len = sizeof(g_last_error) - 1u;
    } else {
        g_last_error_len = (size_t)n;
    }
}

uint64_t bs_win_last_error(uint8_t *buf, size_t len) {
    if (buf != NULL && len > 0u && g_last_error_len > 0u) {
        size_t n = g_last_error_len < len ? g_last_error_len : len;
        memcpy(buf, g_last_error, n);
    }
    return (uint64_t)g_last_error_len;
}

void bs_win_shim_set_error(const char *msg) {
    bs_win_set_error("%s", msg != NULL ? msg : "shim error");
}

typedef struct {
    uint32_t kind;
    uint32_t u0;
    uint32_t u1;
    uint32_t u2;
    uint32_t u3;
    uint64_t u64;
    double f0;
    double f1;
    double f2;
    double f3;
    uint8_t text[BS_WIN_TEXT_CAP];
    size_t text_len;
} BsWinRawEvent;

typedef struct {
    BsWinRawEvent items[BS_WIN_QUEUE_CAP];
    size_t head;
    size_t len;
    uint64_t dropped;
} BsWinRing;

static double bs_win_sanitize_dt(double dt_s) {
    if (!isfinite(dt_s) || dt_s <= 0.0) {
        return 0.0;
    }
    if (dt_s > BS_WIN_MAX_DT_S) {
        return BS_WIN_MAX_DT_S;
    }
    return dt_s;
}

static size_t bs_win_clamp_utf8_len(const uint8_t *src, size_t len) {
    if (src == NULL || len == 0u) {
        return 0u;
    }
    size_t n = len < BS_WIN_TEXT_CAP ? len : BS_WIN_TEXT_CAP;
    if (len > BS_WIN_TEXT_CAP) {
        while (n > 0u && (src[n] & 0xC0u) == 0x80u) {
            n--;
        }
    }
    return n;
}

static void bs_win_ring_push(BsWinRing *q, const BsWinRawEvent *ev) {
    if (q->len == BS_WIN_QUEUE_CAP) {
        q->head = (q->head + 1u) % BS_WIN_QUEUE_CAP;
        q->len--;
        q->dropped++;
    }
    size_t idx = (q->head + q->len) % BS_WIN_QUEUE_CAP;
    q->items[idx] = *ev;
    q->len++;
}

static bool bs_win_ring_pop(BsWinRing *q, BsWinRawEvent *out) {
    if (q->len == 0u) {
        return false;
    }
    *out = q->items[q->head];
    q->head = (q->head + 1u) % BS_WIN_QUEUE_CAP;
    q->len--;
    return true;
}

#if defined(__APPLE__)

@class BsWinDelegate;

@interface BsWinMetalView : NSView
@end

@implementation BsWinMetalView
- (BOOL)wantsUpdateLayer {
    return YES;
}
- (CALayer *)makeBackingLayer {
    return [CAMetalLayer layer];
}
- (BOOL)acceptsFirstResponder {
    return YES;
}
@end

typedef struct {
    bool used;
    bool headless;
    bool shown;
    bool focused;
    bool pointer_locked;
    bool last_scroll_inverted;
    uint32_t gen;
    uint32_t flags;
    uint32_t logical_w;
    uint32_t logical_h;
    double scale;
    NSWindow *window;
    BsWinMetalView *view;
    CAMetalLayer *layer;
    BsWinDelegate *delegate;
    BsWinRing queue;
} BsWinSlot;

static pthread_mutex_t g_mu = PTHREAD_MUTEX_INITIALIZER;
static BsWinSlot g_slots[BS_WIN_MAX_HANDLES];
static uint32_t g_next_gen = 1u;
static bool g_atexit_registered = false;
static bool g_os_cursor_locked = false;
static bool g_app_launched = false;

static void bs_win_reset_slot_locked(BsWinSlot *s) {
    s->used = false;
    s->headless = false;
    s->shown = false;
    s->focused = false;
    s->pointer_locked = false;
    s->last_scroll_inverted = false;
    s->gen = 0u;
    s->flags = 0u;
    s->logical_w = 0u;
    s->logical_h = 0u;
    s->scale = 1.0;
    s->window = nil;
    s->view = nil;
    s->layer = nil;
    s->delegate = nil;
    memset(&s->queue, 0, sizeof(s->queue));
}

static bool bs_win_sync_os_cursor_locked(void) {
    bool want_locked = false;
    for (uint32_t i = 0u; i < BS_WIN_MAX_HANDLES; i++) {
        if (g_slots[i].used && !g_slots[i].headless && g_slots[i].pointer_locked) {
            want_locked = true;
            break;
        }
    }
    if (want_locked == g_os_cursor_locked) {
        return false;
    }
    g_os_cursor_locked = want_locked;
    return true;
}

static void bs_win_apply_os_cursor(bool lock) {
    if (lock) {
        CGAssociateMouseAndMouseCursorPosition(false);
        CGDisplayHideCursor(CGMainDisplayID());
    } else {
        CGAssociateMouseAndMouseCursorPosition(true);
        CGDisplayShowCursor(CGMainDisplayID());
    }
}

static void bs_win_atexit_unlock(void) {
    bool unlock = false;
    pthread_mutex_lock(&g_mu);
    for (uint32_t i = 0u; i < BS_WIN_MAX_HANDLES; i++) {
        if (g_slots[i].used && g_slots[i].pointer_locked && !g_slots[i].headless) {
            g_slots[i].pointer_locked = false;
        }
    }
    if (bs_win_sync_os_cursor_locked()) {
        unlock = !g_os_cursor_locked;
    }
    pthread_mutex_unlock(&g_mu);
    if (unlock) {
        bs_win_apply_os_cursor(false);
    }
}

static uint64_t bs_win_make_handle(uint32_t slot, uint32_t gen) {
    return (((uint64_t)gen) << 32u) | (uint64_t)(slot + 1u);
}

static bool bs_win_lookup_locked(uint64_t handle, uint32_t *out_slot) {
    if (handle == 0u) {
        return false;
    }
    uint32_t raw_slot = (uint32_t)(handle & 0xFFFFFFFFu);
    uint32_t gen = (uint32_t)(handle >> 32u);
    if (raw_slot == 0u || gen == 0u) {
        return false;
    }
    uint32_t slot = raw_slot - 1u;
    if (slot >= BS_WIN_MAX_HANDLES) {
        return false;
    }
    if (!g_slots[slot].used || g_slots[slot].gen != gen) {
        return false;
    }
    *out_slot = slot;
    return true;
}

static void bs_win_apply_layer_metrics(
    NSWindow *win,
    BsWinMetalView *view,
    CAMetalLayer *layer,
    uint32_t flags,
    uint32_t fallback_w,
    uint32_t fallback_h,
    uint32_t *out_lw,
    uint32_t *out_lh,
    double *out_scale) {
    NSRect content = [view bounds];
    double lw = content.size.width > 1.0 ? (double)content.size.width : (double)fallback_w;
    double lh = content.size.height > 1.0 ? (double)content.size.height : (double)fallback_h;
    bool high_dpi = (flags & BS_WIN_FLAG_HIGH_DPI) != 0u;
    double backing = high_dpi ? (double)[win backingScaleFactor] : 1.0;
    if (!isfinite(backing) || backing <= 0.0) {
        backing = 1.0;
    }
    if (layer != nil && lw > 0.0 && lh > 0.0) {
        layer.contentsScale = backing;
        layer.drawableSize = CGSizeMake(lw * backing, lh * backing);
    }
    if (out_lw != NULL) { *out_lw = (uint32_t)llround(lw); }
    if (out_lh != NULL) { *out_lh = (uint32_t)llround(lh); }
    if (out_scale != NULL) { *out_scale = backing; }
}

static void bs_win_push_delegate_event(uint64_t handle, const BsWinRawEvent *ev, bool unlock_on_ev) {
    bool os_changed = false;
    bool os_locked = false;
    pthread_mutex_lock(&g_mu);
    uint32_t idx = 0u;
    if (bs_win_lookup_locked(handle, &idx)) {
        BsWinSlot *s = &g_slots[idx];
        if (ev->kind == BS_WIN_EVT_FOCUS_CHANGED) {
            s->focused = (ev->u0 != 0u);
        } else if (ev->kind == BS_WIN_EVT_RESIZE) {
            s->logical_w = ev->u0;
            s->logical_h = ev->u1;
            s->scale = ev->f0;
        }
        if (unlock_on_ev && s->pointer_locked) {
            s->pointer_locked = false;
            os_changed = bs_win_sync_os_cursor_locked();
            os_locked = g_os_cursor_locked;
        }
        bs_win_ring_push(&s->queue, ev);
    }
    pthread_mutex_unlock(&g_mu);
    if (os_changed) {
        bs_win_apply_os_cursor(os_locked);
    }
}

@interface BsWinDelegate : NSObject <NSWindowDelegate>
@property (nonatomic, assign) uint64_t handle;
@end

@implementation BsWinDelegate
- (void)windowDidResize:(NSNotification *)note {
    NSWindow *win = (NSWindow *)note.object;
    if (win == nil || win.contentView == nil) {
        return;
    }
    NSRect bounds = [win.contentView bounds];
    uint32_t w = (uint32_t)(bounds.size.width > 0.0 ? llround(bounds.size.width) : 0);
    uint32_t h = (uint32_t)(bounds.size.height > 0.0 ? llround(bounds.size.height) : 0);
    double scale = 1.0;
    bool ok = false;
    bool headless = false;
    BsWinMetalView *view = nil;
    CAMetalLayer *layer = nil;
    uint32_t flags = 0u;
    uint32_t fallback_w = 0u;
    uint32_t fallback_h = 0u;
    pthread_mutex_lock(&g_mu);
    uint32_t idx = 0u;
    if (bs_win_lookup_locked(self.handle, &idx)) {
        ok = true;
        headless = g_slots[idx].headless;
        view = g_slots[idx].view;
        layer = g_slots[idx].layer;
        flags = g_slots[idx].flags;
        fallback_w = g_slots[idx].logical_w;
        fallback_h = g_slots[idx].logical_h;
        scale = g_slots[idx].scale;
    }
    pthread_mutex_unlock(&g_mu);
    if (ok && !headless && view != nil) {
        bs_win_apply_layer_metrics(win, view, layer, flags, fallback_w, fallback_h, NULL, NULL, &scale);
    }
    BsWinRawEvent ev = {0};
    ev.kind = BS_WIN_EVT_RESIZE;
    ev.u0 = w;
    ev.u1 = h;
    ev.f0 = scale;
    bs_win_push_delegate_event(self.handle, &ev, false);
}

- (void)windowDidBecomeKey:(NSNotification *)note {
    (void)note;
    BsWinRawEvent ev = {0};
    ev.kind = BS_WIN_EVT_FOCUS_CHANGED;
    ev.u0 = 1u;
    bs_win_push_delegate_event(self.handle, &ev, false);
}

- (void)windowDidResignKey:(NSNotification *)note {
    (void)note;
    BsWinRawEvent ev = {0};
    ev.kind = BS_WIN_EVT_FOCUS_CHANGED;
    ev.u0 = 0u;
    bs_win_push_delegate_event(self.handle, &ev, true);
}

- (BOOL)windowShouldClose:(NSWindow *)sender {
    (void)sender;
    BsWinRawEvent ev = {0};
    ev.kind = BS_WIN_EVT_CLOSE;
    bs_win_push_delegate_event(self.handle, &ev, true);
    return NO;
}
@end

static uint32_t bs_win_map_mods(NSEventModifierFlags flags) {
    uint32_t mods = 0u;
    if ((flags & NSEventModifierFlagShift) != 0) {
        mods |= BS_WIN_MOD_SHIFT;
    }
    if ((flags & NSEventModifierFlagControl) != 0) {
        mods |= BS_WIN_MOD_CTRL;
    }
    if ((flags & NSEventModifierFlagOption) != 0) {
        mods |= BS_WIN_MOD_ALT;
    }
    if ((flags & NSEventModifierFlagCommand) != 0) {
        mods |= BS_WIN_MOD_META;
    }
    return mods;
}

static bool bs_win_has_display(void) {
    uint32_t count = 0u;
    CGError err = CGGetActiveDisplayList(0u, NULL, &count);
    return err == kCGErrorSuccess && count > 0u;
}

static NSString *bs_win_validate_title(const uint8_t *title, size_t title_len) {
    if (title == NULL || title_len == 0u || title_len > BS_WIN_MAX_TITLE_LEN) {
        bs_win_set_error("window title length %zu out of bounds (1..=%u)", title_len, BS_WIN_MAX_TITLE_LEN);
        return nil;
    }
    for (size_t i = 0u; i < title_len; i++) {
        uint8_t b = title[i];
        if (b < 0x20u || b == 0x7Fu) {
            bs_win_set_error("window title contains control byte at index %zu", i);
            return nil;
        }
    }
    NSString *s = [[NSString alloc] initWithBytes:title
                                           length:(NSUInteger)title_len
                                         encoding:NSUTF8StringEncoding];
    if (s == nil || s.length == 0u) {
        bs_win_set_error("window title is not valid non-empty UTF-8");
        return nil;
    }
    return s;
}

static void bs_win_flush_batch(
    uint64_t handle,
    const BsWinRawEvent *batch,
    size_t count,
    bool release_lock,
    bool saw_scroll,
    bool last_scroll_inverted) {
    if (count == 0u && !release_lock && !saw_scroll) {
        return;
    }
    bool os_changed = false;
    bool os_locked = false;
    pthread_mutex_lock(&g_mu);
    uint32_t idx = 0u;
    if (bs_win_lookup_locked(handle, &idx)) {
        BsWinSlot *s = &g_slots[idx];
        for (size_t i = 0u; i < count; i++) {
            bs_win_ring_push(&s->queue, &batch[i]);
        }
        if (release_lock && s->pointer_locked) {
            s->pointer_locked = false;
            os_changed = bs_win_sync_os_cursor_locked();
            os_locked = g_os_cursor_locked;
        }
        if (saw_scroll) {
            s->last_scroll_inverted = last_scroll_inverted;
        }
    }
    pthread_mutex_unlock(&g_mu);
    if (os_changed) {
        bs_win_apply_os_cursor(os_locked);
    }
}

static bool bs_win_snapshot_pump_state(
    uint64_t handle,
    bool *out_headless,
    bool *out_shown,
    NSWindow *__strong *out_window,
    BsWinMetalView *__strong *out_view,
    uint32_t *out_logical_h,
    bool *out_pointer_locked) {
    bool found = false;
    pthread_mutex_lock(&g_mu);
    uint32_t idx = 0u;
    if (bs_win_lookup_locked(handle, &idx)) {
        BsWinSlot *s = &g_slots[idx];
        found = true;
        *out_headless = s->headless;
        *out_shown = s->shown;
        *out_window = s->window;
        *out_view = s->view;
        *out_logical_h = s->logical_h;
        *out_pointer_locked = s->pointer_locked;
    }
    pthread_mutex_unlock(&g_mu);
    return found;
}

static void bs_win_pump_nsevent(uint64_t handle) {
    if (![NSThread isMainThread]) {
        return;
    }
    bool headless = true;
    bool shown = false;
    NSWindow *win = nil;
    BsWinMetalView *view = nil;
    uint32_t logical_h = 0u;
    bool pointer_locked = false;
    if (!bs_win_snapshot_pump_state(handle, &headless, &shown, &win, &view, &logical_h, &pointer_locked)) {
        return;
    }
    if (headless || win == nil || NSApp == nil) {
        return;
    }
    @autoreleasepool {
        BsWinRawEvent batch[BS_WIN_MAX_PUMP * 2u];
        size_t batch_len = 0u;
        bool release_lock = false;
        bool saw_scroll = false;
        bool last_scroll_inverted = false;
        for (uint32_t n = 0u; n < BS_WIN_MAX_PUMP; n++) {
            NSEvent *ev = [NSApp nextEventMatchingMask:NSEventMaskAny
                                             untilDate:[NSDate distantPast]
                                                inMode:NSDefaultRunLoopMode
                                               dequeue:YES];
            if (ev == nil) {
                break;
            }
            NSEventType t = ev.type;
            if (ev.window != nil && ev.window != win) {
                bs_win_flush_batch(handle, batch, batch_len, release_lock, saw_scroll, last_scroll_inverted);
                batch_len = 0u; release_lock = false; saw_scroll = false;
                if (shown) {
                    [NSApp sendEvent:ev];
                }
                (void)bs_win_snapshot_pump_state(handle, &headless, &shown, &win, &view, &logical_h, &pointer_locked);
                continue;
            }
            bool is_mouse_move = (t == NSEventTypeMouseMoved ||
                t == NSEventTypeLeftMouseDragged ||
                t == NSEventTypeRightMouseDragged ||
                t == NSEventTypeOtherMouseDragged);
            bool is_mouse_btn = (t == NSEventTypeLeftMouseDown ||
                t == NSEventTypeLeftMouseUp ||
                t == NSEventTypeRightMouseDown ||
                t == NSEventTypeRightMouseUp ||
                t == NSEventTypeOtherMouseDown ||
                t == NSEventTypeOtherMouseUp);
            if (is_mouse_move || is_mouse_btn) {
                NSPoint loc = [ev locationInWindow];
                NSPoint vp = (view != nil) ? [view convertPoint:loc fromView:nil] : loc;
                bool inside_view = (view == nil) || NSPointInRect(vp, [view bounds]);
                if (!inside_view && !(pointer_locked && is_mouse_move)) {
                    bs_win_flush_batch(handle, batch, batch_len, release_lock, saw_scroll, last_scroll_inverted);
                    batch_len = 0u; release_lock = false; saw_scroll = false;
                    if (shown) {
                        [NSApp sendEvent:ev];
                    }
                    (void)bs_win_snapshot_pump_state(handle, &headless, &shown, &win, &view, &logical_h, &pointer_locked);
                    continue;
                }
                if (is_mouse_move) {
                    BsWinRawEvent re = {0};
                    re.kind = BS_WIN_EVT_POINTER_MOVE;
                    re.f0 = (double)vp.x;
                    re.f1 = (double)logical_h - (double)vp.y;
                    re.f2 = (double)[ev deltaX];
                    re.f3 = (double)[ev deltaY];
                    re.u0 = pointer_locked ? 1u : 0u;
                    batch[batch_len++] = re;
                    continue;
                }
            }
            switch (t) {
            case NSEventTypeLeftMouseDown:
            case NSEventTypeLeftMouseUp: {
                BsWinRawEvent re = {0};
                re.kind = BS_WIN_EVT_POINTER_BUTTON;
                re.u0 = 0u;
                re.u1 = (t == NSEventTypeLeftMouseDown) ? 1u : 0u;
                re.u2 = bs_win_map_mods([ev modifierFlags]);
                batch[batch_len++] = re;
                break;
            }
            case NSEventTypeRightMouseDown:
            case NSEventTypeRightMouseUp: {
                BsWinRawEvent re = {0};
                re.kind = BS_WIN_EVT_POINTER_BUTTON;
                re.u0 = 1u;
                re.u1 = (t == NSEventTypeRightMouseDown) ? 1u : 0u;
                re.u2 = bs_win_map_mods([ev modifierFlags]);
                batch[batch_len++] = re;
                break;
            }
            case NSEventTypeOtherMouseDown:
            case NSEventTypeOtherMouseUp: {
                BsWinRawEvent re = {0};
                re.kind = BS_WIN_EVT_POINTER_BUTTON;
                re.u0 = (uint32_t)[ev buttonNumber];
                re.u1 = (t == NSEventTypeOtherMouseDown) ? 1u : 0u;
                re.u2 = bs_win_map_mods([ev modifierFlags]);
                batch[batch_len++] = re;
                break;
            }
            case NSEventTypeScrollWheel: {
                BsWinRawEvent re = {0};
                re.kind = BS_WIN_EVT_SCROLL;
                re.f0 = (double)[ev scrollingDeltaX];
                re.f1 = (double)[ev scrollingDeltaY];
                re.u0 = [ev hasPreciseScrollingDeltas] ? 1u : 0u;
                re.u1 = [ev isDirectionInvertedFromDevice] ? 1u : 0u;
                saw_scroll = true;
                last_scroll_inverted = (re.u1 != 0u);
                batch[batch_len++] = re;
                break;
            }
            case NSEventTypeKeyDown:
            case NSEventTypeKeyUp: {
                uint32_t kc = (uint32_t)[ev keyCode];
                bool pressed = (t == NSEventTypeKeyDown);
                if (pressed && kc == BS_WIN_KEY_ESCAPE && pointer_locked) {
                    pointer_locked = false;
                    release_lock = true;
                }
                BsWinRawEvent re = {0};
                re.kind = BS_WIN_EVT_KEY;
                re.u0 = kc;
                re.u1 = pressed ? 1u : 0u;
                re.u2 = [ev isARepeat] ? 1u : 0u;
                re.u3 = bs_win_map_mods([ev modifierFlags]);
                batch[batch_len++] = re;
                if (pressed) {
                    NSString *chars = [ev characters];
                    if (chars != nil && chars.length > 0u) {
                        unichar ch0 = [chars characterAtIndex:0u];
                        bool is_fn_key = (ch0 >= 0xF700u && ch0 <= 0xF8FFu);
                        if (!is_fn_key && ch0 >= 0x20u && ch0 != 0x7Fu) {
                            const char *utf8 = [chars UTF8String];
                            if (utf8 != NULL) {
                                BsWinRawEvent te = {0};
                                te.kind = BS_WIN_EVT_TEXT_INPUT;
                                size_t slen = strlen(utf8);
                                size_t copy_n = bs_win_clamp_utf8_len((const uint8_t *)utf8, slen);
                                if (copy_n > 0u) {
                                    memcpy(te.text, utf8, copy_n);
                                    te.text_len = copy_n;
                                    batch[batch_len++] = te;
                                }
                            }
                        }
                    }
                }
                break;
            }
            default:
                bs_win_flush_batch(handle, batch, batch_len, release_lock, saw_scroll, last_scroll_inverted);
                batch_len = 0u; release_lock = false; saw_scroll = false;
                if (shown) {
                    [NSApp sendEvent:ev];
                }
                (void)bs_win_snapshot_pump_state(handle, &headless, &shown, &win, &view, &logical_h, &pointer_locked);
                break;
            }
        }
        bs_win_flush_batch(handle, batch, batch_len, release_lock, saw_scroll, last_scroll_inverted);
    }
}

int32_t bs_win_create(
    const uint8_t *title,
    size_t title_len,
    uint32_t width,
    uint32_t height,
    uint32_t flags,
    uint64_t *out_handle) {
    bs_win_clear_error();
    if (out_handle == NULL) {
        bs_win_set_error("out_handle is null");
        return BS_WIN_ERR_INVALID;
    }
    *out_handle = 0u;
    if (width < BS_WIN_MIN_DIM || width > BS_WIN_MAX_DIM ||
        height < BS_WIN_MIN_DIM || height > BS_WIN_MAX_DIM) {
        bs_win_set_error("window dimensions %ux%u out of bounds (%u..=%u)",
            width, height, BS_WIN_MIN_DIM, BS_WIN_MAX_DIM);
        return BS_WIN_ERR_RANGE;
    }
    if ((flags & ~BS_WIN_FLAG_ALL) != 0u) {
        bs_win_set_error("unknown window flags 0x%x", flags);
        return BS_WIN_ERR_INVALID;
    }
    @autoreleasepool {
        NSString *ns_title = bs_win_validate_title(title, title_len);
        if (ns_title == nil) {
            return BS_WIN_ERR_INVALID;
        }
        bool headless = (flags & BS_WIN_FLAG_HEADLESS) != 0u;
        if (!headless) {
            if (![NSThread isMainThread]) {
                bs_win_set_error("non-headless window creation requires the main thread");
                return BS_WIN_ERR_THREAD;
            }
            if (!bs_win_has_display()) {
                bs_win_set_error("no active display available for AppKit window creation");
                return BS_WIN_ERR_NO_DISPLAY;
            }
        }

        uint32_t slot_idx = BS_WIN_MAX_HANDLES;
        uint32_t gen = 0u;
        pthread_mutex_lock(&g_mu);
        if (!g_atexit_registered) {
            atexit(bs_win_atexit_unlock);
            g_atexit_registered = true;
        }
        for (uint32_t i = 0u; i < BS_WIN_MAX_HANDLES; i++) {
            if (!g_slots[i].used) {
                slot_idx = i;
                break;
            }
        }
        if (slot_idx >= BS_WIN_MAX_HANDLES) {
            pthread_mutex_unlock(&g_mu);
            bs_win_set_error("window handle table full (%u)", BS_WIN_MAX_HANDLES);
            return BS_WIN_ERR_NO_SLOTS;
        }
        gen = g_next_gen++;
        if (g_next_gen == 0u) {
            g_next_gen = 1u;
        }
        uint64_t handle = bs_win_make_handle(slot_idx, gen);
        bs_win_reset_slot_locked(&g_slots[slot_idx]);
        g_slots[slot_idx].used = true;
        g_slots[slot_idx].headless = headless;
        g_slots[slot_idx].focused = true;
        g_slots[slot_idx].gen = gen;
        g_slots[slot_idx].flags = flags;
        g_slots[slot_idx].logical_w = width;
        g_slots[slot_idx].logical_h = height;
        g_slots[slot_idx].scale = 1.0;
        pthread_mutex_unlock(&g_mu);

        if (headless) {
            *out_handle = handle;
            return BS_WIN_OK;
        }

        @try {
            (void)[NSApplication sharedApplication];
            NSWindowStyleMask mask = NSWindowStyleMaskTitled |
                NSWindowStyleMaskClosable |
                NSWindowStyleMaskMiniaturizable;
            if ((flags & BS_WIN_FLAG_RESIZABLE) != 0u) {
                mask |= NSWindowStyleMaskResizable;
            }
            NSRect rect = NSMakeRect(0.0, 0.0, (CGFloat)width, (CGFloat)height);
            NSWindow *win = [[NSWindow alloc] initWithContentRect:rect
                                                        styleMask:mask
                                                          backing:NSBackingStoreBuffered
                                                            defer:NO];
            if (win == nil) {
                @throw [NSException exceptionWithName:@"BsWinCreateFailed"
                                               reason:@"NSWindow init returned nil"
                                             userInfo:nil];
            }
            win.releasedWhenClosed = NO;
            win.title = ns_title;
            win.acceptsMouseMovedEvents = YES;

            BsWinMetalView *view = [[BsWinMetalView alloc] initWithFrame:rect];
            view.wantsLayer = YES;
            CAMetalLayer *layer = (CAMetalLayer *)view.layer;
            if (layer == nil || ![layer isKindOfClass:[CAMetalLayer class]]) {
                layer = [CAMetalLayer layer];
                view.layer = layer;
            }
            bool high_dpi = (flags & BS_WIN_FLAG_HIGH_DPI) != 0u;
            double backing = high_dpi ? (double)[win backingScaleFactor] : 1.0;
            if (!isfinite(backing) || backing <= 0.0) {
                backing = 1.0;
            }
            layer.contentsScale = backing;
            layer.drawableSize = CGSizeMake((CGFloat)width * backing, (CGFloat)height * backing);
            layer.displaySyncEnabled = ((flags & BS_WIN_FLAG_VSYNC) != 0u);
            layer.presentsWithTransaction = NO;
            layer.maximumDrawableCount = 3;
            layer.allowsNextDrawableTimeout = YES;
            win.contentView = view;

            BsWinDelegate *del = [[BsWinDelegate alloc] init];
            del.handle = handle;
            win.delegate = del;
            [win orderOut:nil];

            pthread_mutex_lock(&g_mu);
            g_slots[slot_idx].window = win;
            g_slots[slot_idx].view = view;
            g_slots[slot_idx].layer = layer;
            g_slots[slot_idx].delegate = del;
            g_slots[slot_idx].scale = backing;
            pthread_mutex_unlock(&g_mu);

            *out_handle = handle;
            return BS_WIN_OK;
        } @catch (NSException *ex) {
            pthread_mutex_lock(&g_mu);
            bs_win_reset_slot_locked(&g_slots[slot_idx]);
            pthread_mutex_unlock(&g_mu);
            bs_win_set_error("AppKit window creation failed: %s",
                ex.reason != nil ? [ex.reason UTF8String] : "unknown exception");
            return BS_WIN_ERR_NO_DISPLAY;
        }
    }
}

int32_t bs_win_show(uint64_t handle) {
    bs_win_clear_error();
    NSWindow *win = nil;
    bool headless = false;
    bool need_launch = false;
    pthread_mutex_lock(&g_mu);
    uint32_t idx = 0u;
    if (!bs_win_lookup_locked(handle, &idx)) {
        pthread_mutex_unlock(&g_mu);
        bs_win_set_error("invalid window handle");
        return BS_WIN_ERR_STATE;
    }
    headless = g_slots[idx].headless;
    win = g_slots[idx].window;
    g_slots[idx].shown = true;
    if (!headless && !g_app_launched) {
        g_app_launched = true;
        need_launch = true;
    }
    pthread_mutex_unlock(&g_mu);

    if (headless) {
        return BS_WIN_OK;
    }
    if (![NSThread isMainThread]) {
        bs_win_set_error("bs_win_show requires the main thread");
        return BS_WIN_ERR_THREAD;
    }
    @autoreleasepool {
        [NSApp setActivationPolicy:NSApplicationActivationPolicyRegular];
        if (need_launch) {
            [NSApp finishLaunching];
        }
        [win makeKeyAndOrderFront:nil];
        [NSApp activateIgnoringOtherApps:YES];
    }
    return BS_WIN_OK;
}

int32_t bs_win_layer_ptr(uint64_t handle, uint64_t *out_ptr) {
    bs_win_clear_error();
    if (out_ptr == NULL) {
        bs_win_set_error("out_ptr is null");
        return BS_WIN_ERR_INVALID;
    }
    *out_ptr = 0u;
    pthread_mutex_lock(&g_mu);
    uint32_t idx = 0u;
    if (!bs_win_lookup_locked(handle, &idx)) {
        pthread_mutex_unlock(&g_mu);
        bs_win_set_error("invalid window handle");
        return BS_WIN_ERR_STATE;
    }
    CAMetalLayer *layer = g_slots[idx].layer;
    *out_ptr = (layer != nil) ? (uint64_t)(uintptr_t)(__bridge void *)layer : 0u;
    pthread_mutex_unlock(&g_mu);
    return BS_WIN_OK;
}

int32_t bs_win_drawable_size(
    uint64_t handle,
    uint32_t *out_w,
    uint32_t *out_h,
    double *out_scale) {
    bs_win_clear_error();
    if (out_w == NULL || out_h == NULL || out_scale == NULL) {
        bs_win_set_error("drawable_size output pointer is null");
        return BS_WIN_ERR_INVALID;
    }
    *out_w = 0u;
    *out_h = 0u;
    *out_scale = 1.0;
    bool headless = true;
    uint32_t flags = 0u;
    uint32_t lw = 0u;
    uint32_t lh = 0u;
    double scale = 1.0;
    NSWindow *win = nil;
    BsWinMetalView *view = nil;
    CAMetalLayer *layer = nil;
    pthread_mutex_lock(&g_mu);
    uint32_t idx = 0u;
    if (!bs_win_lookup_locked(handle, &idx)) {
        pthread_mutex_unlock(&g_mu);
        bs_win_set_error("invalid window handle");
        return BS_WIN_ERR_STATE;
    }
    BsWinSlot *s = &g_slots[idx];
    headless = s->headless;
    flags = s->flags;
    lw = s->logical_w;
    lh = s->logical_h;
    scale = s->scale;
    win = s->window;
    view = s->view;
    layer = s->layer;
    pthread_mutex_unlock(&g_mu);

    if (!headless && [NSThread isMainThread] && win != nil && view != nil) {
        bs_win_apply_layer_metrics(win, view, layer, flags, lw, lh, &lw, &lh, &scale);
        pthread_mutex_lock(&g_mu);
        if (bs_win_lookup_locked(handle, &idx)) {
            g_slots[idx].logical_w = lw;
            g_slots[idx].logical_h = lh;
            g_slots[idx].scale = scale;
        }
        pthread_mutex_unlock(&g_mu);
    }
    uint32_t pw = (uint32_t)llround((double)lw * scale);
    uint32_t ph = (uint32_t)llround((double)lh * scale);
    *out_w = pw;
    *out_h = ph;
    *out_scale = scale;
    return BS_WIN_OK;
}

int32_t bs_win_set_pointer_lock(uint64_t handle, uint32_t locked) {
    bs_win_clear_error();
    bool target = (locked != 0u);
    bool os_changed = false;
    bool os_locked = false;
    pthread_mutex_lock(&g_mu);
    uint32_t idx = 0u;
    if (!bs_win_lookup_locked(handle, &idx)) {
        pthread_mutex_unlock(&g_mu);
        bs_win_set_error("invalid window handle");
        return BS_WIN_ERR_STATE;
    }
    g_slots[idx].pointer_locked = target;
    os_changed = bs_win_sync_os_cursor_locked();
    os_locked = g_os_cursor_locked;
    pthread_mutex_unlock(&g_mu);

    if (os_changed) {
        bs_win_apply_os_cursor(os_locked);
    }
    return BS_WIN_OK;
}

int32_t bs_win_pointer_locked(uint64_t handle, uint32_t *out_locked) {
    bs_win_clear_error();
    if (out_locked == NULL) {
        bs_win_set_error("out_locked is null");
        return BS_WIN_ERR_INVALID;
    }
    *out_locked = 0u;
    pthread_mutex_lock(&g_mu);
    uint32_t idx = 0u;
    if (!bs_win_lookup_locked(handle, &idx)) {
        pthread_mutex_unlock(&g_mu);
        bs_win_set_error("invalid window handle");
        return BS_WIN_ERR_STATE;
    }
    *out_locked = g_slots[idx].pointer_locked ? 1u : 0u;
    pthread_mutex_unlock(&g_mu);
    return BS_WIN_OK;
}

int32_t bs_win_last_scroll_inverted(uint64_t handle, uint32_t *out_inverted) {
    bs_win_clear_error();
    if (out_inverted == NULL) {
        bs_win_set_error("out_inverted is null");
        return BS_WIN_ERR_INVALID;
    }
    *out_inverted = 0u;
    pthread_mutex_lock(&g_mu);
    uint32_t idx = 0u;
    if (!bs_win_lookup_locked(handle, &idx)) {
        pthread_mutex_unlock(&g_mu);
        bs_win_set_error("invalid window handle");
        return BS_WIN_ERR_STATE;
    }
    *out_inverted = g_slots[idx].last_scroll_inverted ? 1u : 0u;
    pthread_mutex_unlock(&g_mu);
    return BS_WIN_OK;
}

int32_t bs_win_vsync_hz(uint64_t handle, double *out_hz) {
    bs_win_clear_error();
    if (out_hz == NULL) {
        bs_win_set_error("out_hz is null");
        return BS_WIN_ERR_INVALID;
    }
    *out_hz = BS_WIN_DEFAULT_VSYNC_HZ;
    NSWindow *win = nil;
    bool headless = false;
    pthread_mutex_lock(&g_mu);
    uint32_t idx = 0u;
    if (!bs_win_lookup_locked(handle, &idx)) {
        pthread_mutex_unlock(&g_mu);
        bs_win_set_error("invalid window handle");
        return BS_WIN_ERR_STATE;
    }
    headless = g_slots[idx].headless;
    win = g_slots[idx].window;
    pthread_mutex_unlock(&g_mu);

    if (headless || win == nil || ![NSThread isMainThread]) {
        return BS_WIN_OK;
    }
    @autoreleasepool {
        NSScreen *screen = win.screen != nil ? win.screen : [NSScreen mainScreen];
        double hz = BS_WIN_DEFAULT_VSYNC_HZ;
        if (screen != nil) {
            if (@available(macOS 12.0, *)) {
                NSInteger max_fps = [screen maximumFramesPerSecond];
                if (max_fps > 0) {
                    hz = (double)max_fps;
                }
            }
        }
        if (!isfinite(hz) || hz < 24.0) {
            hz = BS_WIN_DEFAULT_VSYNC_HZ;
        } else if (hz > 480.0) {
            hz = 480.0;
        }
        *out_hz = hz;
    }
    return BS_WIN_OK;
}

int32_t bs_win_push_synthetic_event(
    uint64_t handle,
    uint32_t kind,
    uint32_t u0,
    uint32_t u1,
    uint32_t u2,
    uint32_t u3,
    uint64_t u64,
    double f0,
    double f1,
    double f2,
    double f3,
    const uint8_t *text,
    size_t text_len) {
    bs_win_clear_error();
    if (kind < BS_WIN_EVT_CLOSE || kind > BS_WIN_EVT_TICK) {
        bs_win_set_error("invalid synthetic event kind %u", kind);
        return BS_WIN_ERR_INVALID;
    }
    BsWinRawEvent ev = {0};
    ev.kind = kind;
    ev.u0 = u0;
    ev.u1 = u1;
    ev.u2 = u2;
    ev.u3 = u3;
    ev.u64 = u64;
    ev.f0 = (kind == BS_WIN_EVT_TICK) ? bs_win_sanitize_dt(f0) : f0;
    ev.f1 = f1;
    ev.f2 = f2;
    ev.f3 = f3;
    if (kind == BS_WIN_EVT_TEXT_INPUT && text != NULL && text_len > 0u) {
        size_t copy_n = bs_win_clamp_utf8_len(text, text_len);
        memcpy(ev.text, text, copy_n);
        ev.text_len = copy_n;
    }

    pthread_mutex_lock(&g_mu);
    uint32_t idx = 0u;
    if (!bs_win_lookup_locked(handle, &idx)) {
        pthread_mutex_unlock(&g_mu);
        bs_win_set_error("invalid window handle");
        return BS_WIN_ERR_STATE;
    }
    bs_win_ring_push(&g_slots[idx].queue, &ev);
    pthread_mutex_unlock(&g_mu);
    return BS_WIN_OK;
}

int32_t bs_win_poll_event(
    uint64_t handle,
    uint32_t *out_kind,
    uint32_t *out_u0,
    uint32_t *out_u1,
    uint32_t *out_u2,
    uint32_t *out_u3,
    uint64_t *out_u64,
    double *out_f0,
    double *out_f1,
    double *out_f2,
    double *out_f3,
    uint8_t *out_text,
    size_t text_cap,
    uint64_t *out_text_len) {
    bs_win_clear_error();
    if (out_kind == NULL || out_u0 == NULL || out_u1 == NULL ||
        out_u2 == NULL || out_u3 == NULL || out_u64 == NULL ||
        out_f0 == NULL || out_f1 == NULL || out_f2 == NULL ||
        out_f3 == NULL || out_text_len == NULL) {
        bs_win_set_error("poll_event output pointer is null");
        return BS_WIN_ERR_INVALID;
    }
    *out_kind = BS_WIN_EVT_NONE;
    *out_u0 = 0u;
    *out_u1 = 0u;
    *out_u2 = 0u;
    *out_u3 = 0u;
    *out_u64 = 0u;
    *out_f0 = 0.0;
    *out_f1 = 0.0;
    *out_f2 = 0.0;
    *out_f3 = 0.0;
    *out_text_len = 0u;

    bs_win_pump_nsevent(handle);

    BsWinRawEvent ev = {0};
    bool got = false;
    pthread_mutex_lock(&g_mu);
    uint32_t idx = 0u;
    if (!bs_win_lookup_locked(handle, &idx)) {
        pthread_mutex_unlock(&g_mu);
        bs_win_set_error("invalid window handle");
        return BS_WIN_ERR_STATE;
    }
    BsWinSlot *s = &g_slots[idx];
    got = bs_win_ring_pop(&s->queue, &ev);
    if (got && ev.kind == BS_WIN_EVT_SCROLL) {
        s->last_scroll_inverted = (ev.u1 != 0u);
    }
    pthread_mutex_unlock(&g_mu);

    if (!got) {
        return BS_WIN_OK;
    }
    *out_kind = ev.kind;
    *out_u0 = ev.u0;
    *out_u1 = ev.u1;
    *out_u2 = ev.u2;
    *out_u3 = ev.u3;
    *out_u64 = ev.u64;
    *out_f0 = ev.f0;
    *out_f1 = ev.f1;
    *out_f2 = ev.f2;
    *out_f3 = ev.f3;
    if (ev.text_len > 0u && out_text != NULL && text_cap > 0u) {
        size_t copy_n = ev.text_len < text_cap ? ev.text_len : text_cap;
        memcpy(out_text, ev.text, copy_n);
        *out_text_len = (uint64_t)copy_n;
    }
    return BS_WIN_OK;
}

int32_t bs_win_queue_stats(uint64_t handle, uint64_t *out_len, uint64_t *out_dropped) {
    bs_win_clear_error();
    if (out_len == NULL || out_dropped == NULL) {
        bs_win_set_error("queue_stats output pointer is null");
        return BS_WIN_ERR_INVALID;
    }
    *out_len = 0u;
    *out_dropped = 0u;
    pthread_mutex_lock(&g_mu);
    uint32_t idx = 0u;
    if (!bs_win_lookup_locked(handle, &idx)) {
        pthread_mutex_unlock(&g_mu);
        bs_win_set_error("invalid window handle");
        return BS_WIN_ERR_STATE;
    }
    *out_len = (uint64_t)g_slots[idx].queue.len;
    *out_dropped = g_slots[idx].queue.dropped;
    pthread_mutex_unlock(&g_mu);
    return BS_WIN_OK;
}

int32_t bs_win_destroy(uint64_t handle) {
    bs_win_clear_error();
    NSWindow *win = nil;
    BsWinDelegate *del = nil;
    pthread_mutex_lock(&g_mu);
    uint32_t idx = 0u;
    if (!bs_win_lookup_locked(handle, &idx)) {
        pthread_mutex_unlock(&g_mu);
        bs_win_set_error("invalid window handle");
        return BS_WIN_ERR_STATE;
    }
    win = g_slots[idx].window;
    del = g_slots[idx].delegate;
    bs_win_reset_slot_locked(&g_slots[idx]);
    bool os_changed = bs_win_sync_os_cursor_locked();
    bool os_locked = g_os_cursor_locked;
    pthread_mutex_unlock(&g_mu);

    if (os_changed) {
        bs_win_apply_os_cursor(os_locked);
    }
    if (win != nil) {
        if ([NSThread isMainThread]) {
            @autoreleasepool {
                win.delegate = nil;
                win.contentView = nil;
                [win orderOut:nil];
                [win close];
            }
        }
    }
    (void)del;
    return BS_WIN_OK;
}

static uint64_t bs_win_monotonic_ms(void) {
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) {
        return 0u;
    }
    return (uint64_t)ts.tv_sec * 1000u + (uint64_t)(ts.tv_nsec / 1000000L);
}

static size_t bs_win_sanitize_ascii_name(const char *src, size_t src_len, char *out, size_t cap) {
    if (out == NULL || cap == 0u) {
        return 0u;
    }
    out[0] = '\0';
    if (src == NULL || src_len == 0u || cap < 2u) {
        return 0u;
    }
    size_t lim = cap - 1u;
    size_t n = 0u;
    for (size_t i = 0u; i < src_len && n < lim; i++) {
        unsigned char c = (unsigned char)src[i];
        if (c < 0x20u || c >= 0x7Fu || c == (unsigned char)'|') {
            continue;
        }
        if (c == (unsigned char)' ' && n == 0u) {
            continue;
        }
        out[n++] = (char)c;
    }
    while (n > 0u && out[n - 1u] == ' ') {
        n--;
    }
    out[n] = '\0';
    return n;
}

static void bs_win_append_line(uint8_t *out_buf, size_t cap, size_t *pos, const char *prefix, const char *name, size_t name_len) {
    if (out_buf == NULL || pos == NULL || name == NULL || name_len == 0u) {
        return;
    }
    size_t plen = prefix != NULL ? strlen(prefix) : 0u;
    if (*pos >= cap) {
        return;
    }
    size_t rem = cap - *pos;
    if (plen > rem || name_len > rem - plen || 1u > rem - plen - name_len) {
        return;
    }
    if (plen > 0u) {
        memcpy(out_buf + *pos, prefix, plen);
        *pos += plen;
    }
    memcpy(out_buf + *pos, name, name_len);
    *pos += name_len;
    out_buf[(*pos)++] = (uint8_t)'\n';
}

int32_t bs_win_list_screens(uint8_t *out_buf, size_t cap, uint64_t *out_len) {
    bs_win_clear_error();
    if (out_len == NULL || (cap > 0u && out_buf == NULL)) {
        bs_win_set_error("invalid buffer arguments for list_screens");
        return BS_WIN_ERR_INVALID;
    }
    *out_len = 0u;
    if (!bs_win_has_display() || ![NSThread isMainThread]) {
        return BS_WIN_OK;
    }
    size_t pos = 0u;
    @autoreleasepool {
        NSScreen *main_scr = [NSScreen mainScreen];
        NSArray<NSScreen *> *screens = [NSScreen screens];
        for (NSScreen *scr in screens) {
            NSString *raw = nil;
            if (@available(macOS 10.15, *)) {
                raw = [scr localizedName];
            }
            const char *utf8 = raw != nil ? [raw UTF8String] : NULL;
            char clean[128];
            size_t nlen = bs_win_sanitize_ascii_name(utf8, utf8 != NULL ? strlen(utf8) : 0u, clean, sizeof(clean));
            if (nlen == 0u) {
                memcpy(clean, "Display", 8u);
                nlen = 7u;
            }
            const char *tag = (scr == main_scr) ? "MAIN|" : "EXT|";
            bs_win_append_line(out_buf, cap, &pos, tag, clean, nlen);
        }
    }
    *out_len = (uint64_t)pos;
    return BS_WIN_OK;
}

#define BS_WIN_AIRPLAY_MAX_NAMES 32u
#define BS_WIN_AIRPLAY_NAME_CAP 128u

typedef struct {
    char names[BS_WIN_AIRPLAY_MAX_NAMES][BS_WIN_AIRPLAY_NAME_CAP];
    size_t lens[BS_WIN_AIRPLAY_MAX_NAMES];
    size_t count;
} BsWinAirPlayList;

static bool bs_win_airplay_contains(const BsWinAirPlayList *list, const char *name, size_t nlen) {
    for (size_t i = 0u; i < list->count; i++) {
        if (list->lens[i] == nlen && strncasecmp(list->names[i], name, nlen) == 0) {
            return true;
        }
    }
    return false;
}

static void DNSSD_API bs_win_airplay_browse_cb(
    DNSServiceRef sd_ref,
    DNSServiceFlags flags,
    uint32_t interface_index,
    DNSServiceErrorType err,
    const char *service_name,
    const char *regtype,
    const char *reply_domain,
    void *ctx) {
    (void)sd_ref;
    (void)interface_index;
    (void)regtype;
    (void)reply_domain;
    if (err != kDNSServiceErr_NoError || (flags & kDNSServiceFlagsAdd) == 0u || service_name == NULL || ctx == NULL) {
        return;
    }
    BsWinAirPlayList *list = (BsWinAirPlayList *)ctx;
    if (list->count >= BS_WIN_AIRPLAY_MAX_NAMES) {
        return;
    }
    char clean[BS_WIN_AIRPLAY_NAME_CAP];
    size_t nlen = bs_win_sanitize_ascii_name(service_name, strlen(service_name), clean, sizeof(clean));
    if (nlen == 0u || bs_win_airplay_contains(list, clean, nlen)) {
        return;
    }
    memcpy(list->names[list->count], clean, nlen + 1u);
    list->lens[list->count] = nlen;
    list->count++;
}

int32_t bs_win_discover_airplay(uint8_t *out_buf, size_t cap, uint32_t timeout_ms, uint64_t *out_len) {
    bs_win_clear_error();
    if (out_len == NULL || (cap > 0u && out_buf == NULL)) {
        bs_win_set_error("invalid buffer arguments for discover_airplay");
        return BS_WIN_ERR_INVALID;
    }
    *out_len = 0u;
    uint32_t clamped = timeout_ms > BS_WIN_MAX_DISCOVER_MS ? BS_WIN_MAX_DISCOVER_MS : timeout_ms;
    if (clamped == 0u) {
        return BS_WIN_OK;
    }
    BsWinAirPlayList list;
    memset(&list, 0, sizeof(list));
    DNSServiceRef sd = NULL;
    DNSServiceErrorType err = DNSServiceBrowse(
        &sd,
        0u,
        0u,
        "_airplay._tcp.",
        NULL,
        bs_win_airplay_browse_cb,
        &list);
    if (err != kDNSServiceErr_NoError || sd == NULL) {
        if (sd != NULL) {
            DNSServiceRefDeallocate(sd);
        }
        return BS_WIN_OK;
    }
    int fd = DNSServiceRefSockFD(sd);
    if (fd >= 0) {
        uint64_t start_ms = bs_win_monotonic_ms();
        uint64_t deadline_ms = start_ms + (uint64_t)clamped;
        while (list.count < BS_WIN_AIRPLAY_MAX_NAMES) {
            uint64_t now_ms = bs_win_monotonic_ms();
            if (now_ms >= deadline_ms) {
                break;
            }
            uint64_t rem = deadline_ms - now_ms;
            struct pollfd pfd;
            pfd.fd = fd;
            pfd.events = POLLIN;
            pfd.revents = 0;
            int prc = poll(&pfd, 1u, (int)rem);
            if (prc <= 0) {
                break;
            }
            if ((pfd.revents & POLLIN) == 0) {
                break;
            }
            DNSServiceErrorType proc_err = DNSServiceProcessResult(sd);
            if (proc_err != kDNSServiceErr_NoError) {
                break;
            }
        }
    }
    DNSServiceRefDeallocate(sd);
    size_t pos = 0u;
    for (size_t i = 0u; i < list.count; i++) {
        bs_win_append_line(out_buf, cap, &pos, NULL, list.names[i], list.lens[i]);
    }
    *out_len = (uint64_t)pos;
    return BS_WIN_OK;
}

int32_t bs_win_toggle_external_screen(uint64_t handle, const uint8_t *pref, size_t pref_len, int32_t *out_state) {
    bs_win_clear_error();
    if (out_state == NULL || (pref_len > 0u && pref == NULL)) {
        bs_win_set_error("invalid arguments for toggle_external_screen");
        return BS_WIN_ERR_INVALID;
    }
    *out_state = -1;
    bool headless = true;
    NSWindow *win = nil;
    pthread_mutex_lock(&g_mu);
    uint32_t idx = 0u;
    if (!bs_win_lookup_locked(handle, &idx)) {
        pthread_mutex_unlock(&g_mu);
        bs_win_set_error("invalid window handle");
        return BS_WIN_ERR_STATE;
    }
    headless = g_slots[idx].headless;
    win = g_slots[idx].window;
    pthread_mutex_unlock(&g_mu);
    if (headless || win == nil || ![NSThread isMainThread] || !bs_win_has_display()) {
        return BS_WIN_OK;
    }
    @autoreleasepool {
        NSScreen *main_scr = [NSScreen mainScreen];
        if (main_scr == nil) {
            return BS_WIN_OK;
        }
        if (win.screen != nil && win.screen != main_scr) {
            [win setFrame:[main_scr visibleFrame] display:YES animate:YES];
            [win makeKeyAndOrderFront:nil];
            *out_state = 0;
            return BS_WIN_OK;
        }
        char pref_clean[128];
        size_t clean_len = 0u;
        if (pref_len > 0u) {
            size_t bounded = pref_len > 127u ? 127u : pref_len;
            clean_len = bs_win_sanitize_ascii_name((const char *)pref, bounded, pref_clean, sizeof(pref_clean));
        }
        NSString *pref_ns = clean_len > 0u
            ? [[NSString alloc] initWithBytes:pref_clean length:clean_len encoding:NSASCIIStringEncoding]
            : nil;
        NSScreen *target = nil;
        for (NSScreen *scr in [NSScreen screens]) {
            if (scr == main_scr) {
                continue;
            }
            if (pref_ns == nil || pref_ns.length == 0u) {
                target = scr;
                break;
            }
            NSString *sname = nil;
            if (@available(macOS 10.15, *)) {
                sname = [scr localizedName];
            }
            if (sname != nil && [sname rangeOfString:pref_ns options:NSCaseInsensitiveSearch].location != NSNotFound) {
                target = scr;
                break;
            }
        }
        if (target == nil) {
            *out_state = -1;
            return BS_WIN_OK;
        }
        [win setFrame:[target visibleFrame] display:YES animate:YES];
        [win makeKeyAndOrderFront:nil];
        *out_state = 1;
    }
    return BS_WIN_OK;
}

int32_t bs_win_open_display_picker(void) {
    bs_win_clear_error();
    if (![NSThread isMainThread] || !bs_win_has_display()) {
        return BS_WIN_OK;
    }
    @autoreleasepool {
        NSURL *url = [NSURL URLWithString:@"x-apple.systempreferences:com.apple.Displays-Settings.extension"];
        if (url != nil) {
            [[NSWorkspace sharedWorkspace] openURL:url];
        }
    }
    return BS_WIN_OK;
}

#else

int32_t bs_win_create(
    const uint8_t *title, size_t title_len,
    uint32_t width, uint32_t height, uint32_t flags, uint64_t *out_handle) {
    (void)title; (void)title_len; (void)width; (void)height; (void)flags;
    if (out_handle != NULL) { *out_handle = 0u; }
    bs_win_set_error("bs_window_live native windowing is only implemented on macOS");
    return BS_WIN_ERR_UNSUPPORTED;
}
int32_t bs_win_show(uint64_t handle) {
    (void)handle;
    bs_win_set_error("bs_window_live native windowing is only implemented on macOS");
    return BS_WIN_ERR_UNSUPPORTED;
}
int32_t bs_win_layer_ptr(uint64_t handle, uint64_t *out_ptr) {
    (void)handle; if (out_ptr != NULL) { *out_ptr = 0u; }
    bs_win_set_error("bs_window_live native windowing is only implemented on macOS");
    return BS_WIN_ERR_UNSUPPORTED;
}
int32_t bs_win_drawable_size(uint64_t handle, uint32_t *out_w, uint32_t *out_h, double *out_scale) {
    (void)handle; (void)out_w; (void)out_h; (void)out_scale;
    bs_win_set_error("bs_window_live native windowing is only implemented on macOS");
    return BS_WIN_ERR_UNSUPPORTED;
}
int32_t bs_win_set_pointer_lock(uint64_t handle, uint32_t locked) {
    (void)handle; (void)locked;
    bs_win_set_error("bs_window_live native windowing is only implemented on macOS");
    return BS_WIN_ERR_UNSUPPORTED;
}
int32_t bs_win_pointer_locked(uint64_t handle, uint32_t *out_locked) {
    (void)handle; if (out_locked != NULL) { *out_locked = 0u; }
    bs_win_set_error("bs_window_live native windowing is only implemented on macOS");
    return BS_WIN_ERR_UNSUPPORTED;
}
int32_t bs_win_last_scroll_inverted(uint64_t handle, uint32_t *out_inverted) {
    (void)handle; if (out_inverted != NULL) { *out_inverted = 0u; }
    bs_win_set_error("bs_window_live native windowing is only implemented on macOS");
    return BS_WIN_ERR_UNSUPPORTED;
}
int32_t bs_win_vsync_hz(uint64_t handle, double *out_hz) {
    (void)handle; if (out_hz != NULL) { *out_hz = BS_WIN_DEFAULT_VSYNC_HZ; }
    bs_win_set_error("bs_window_live native windowing is only implemented on macOS");
    return BS_WIN_ERR_UNSUPPORTED;
}
int32_t bs_win_push_synthetic_event(
    uint64_t handle, uint32_t kind, uint32_t u0, uint32_t u1, uint32_t u2, uint32_t u3,
    uint64_t u64, double f0, double f1, double f2, double f3, const uint8_t *text, size_t text_len) {
    (void)handle; (void)kind; (void)u0; (void)u1; (void)u2; (void)u3;
    (void)u64; (void)f0; (void)f1; (void)f2; (void)f3; (void)text; (void)text_len;
    bs_win_set_error("bs_window_live native windowing is only implemented on macOS");
    return BS_WIN_ERR_UNSUPPORTED;
}
int32_t bs_win_poll_event(
    uint64_t handle, uint32_t *out_kind, uint32_t *out_u0, uint32_t *out_u1, uint32_t *out_u2,
    uint32_t *out_u3, uint64_t *out_u64, double *out_f0, double *out_f1, double *out_f2,
    double *out_f3, uint8_t *out_text, size_t text_cap, uint64_t *out_text_len) {
    (void)handle; (void)out_kind; (void)out_u0; (void)out_u1; (void)out_u2; (void)out_u3;
    (void)out_u64; (void)out_f0; (void)out_f1; (void)out_f2; (void)out_f3;
    (void)out_text; (void)text_cap; (void)out_text_len;
    bs_win_set_error("bs_window_live native windowing is only implemented on macOS");
    return BS_WIN_ERR_UNSUPPORTED;
}
int32_t bs_win_queue_stats(uint64_t handle, uint64_t *out_len, uint64_t *out_dropped) {
    (void)handle; (void)out_len; (void)out_dropped;
    bs_win_set_error("bs_window_live native windowing is only implemented on macOS");
    return BS_WIN_ERR_UNSUPPORTED;
}
int32_t bs_win_destroy(uint64_t handle) {
    (void)handle;
    bs_win_set_error("bs_window_live native windowing is only implemented on macOS");
    return BS_WIN_ERR_UNSUPPORTED;
}
int32_t bs_win_list_screens(uint8_t *out_buf, size_t cap, uint64_t *out_len) {
    (void)out_buf; (void)cap;
    if (out_len != NULL) { *out_len = 0u; }
    bs_win_set_error("bs_window_live native windowing is only implemented on macOS");
    return BS_WIN_ERR_UNSUPPORTED;
}
int32_t bs_win_discover_airplay(uint8_t *out_buf, size_t cap, uint32_t timeout_ms, uint64_t *out_len) {
    (void)out_buf; (void)cap; (void)timeout_ms;
    if (out_len != NULL) { *out_len = 0u; }
    bs_win_set_error("bs_window_live native windowing is only implemented on macOS");
    return BS_WIN_ERR_UNSUPPORTED;
}
int32_t bs_win_toggle_external_screen(uint64_t handle, const uint8_t *pref, size_t pref_len, int32_t *out_state) {
    (void)handle; (void)pref; (void)pref_len;
    if (out_state != NULL) { *out_state = -1; }
    bs_win_set_error("bs_window_live native windowing is only implemented on macOS");
    return BS_WIN_ERR_UNSUPPORTED;
}
int32_t bs_win_open_display_picker(void) {
    bs_win_set_error("bs_window_live native windowing is only implemented on macOS");
    return BS_WIN_ERR_UNSUPPORTED;
}

#endif
