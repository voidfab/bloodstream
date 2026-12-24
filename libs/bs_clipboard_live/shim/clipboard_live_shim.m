#include "clipboard_live_shim.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#if defined(__APPLE__)
#import <AppKit/AppKit.h>
#import <Foundation/Foundation.h>
#include <pthread.h>
#endif

#define BS_CB_ERR_BUF_SIZE 512u

static _Thread_local char g_last_error[BS_CB_ERR_BUF_SIZE];
static _Thread_local size_t g_last_error_len = 0u;

static void bs_cb_clear_error(void) {
    g_last_error[0] = '\0';
    g_last_error_len = 0u;
}

static void bs_cb_set_error(const char *fmt, ...) {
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

uint64_t bs_clipboard_live_last_error(uint8_t *buf, size_t len) {
    if (buf != NULL && len > 0u && g_last_error_len > 0u) {
        size_t n = g_last_error_len < len ? g_last_error_len : len;
        memcpy(buf, g_last_error, n);
    }
    return (uint64_t)g_last_error_len;
}

#if defined(__APPLE__)

static pthread_mutex_t g_table_mu = PTHREAD_MUTEX_INITIALIZER;
static bool g_slot_used[BS_CLIPBOARD_LIVE_MAX_HANDLES];
static uint32_t g_slot_gen[BS_CLIPBOARD_LIVE_MAX_HANDLES];
static NSPasteboard *g_slot_pb[BS_CLIPBOARD_LIVE_MAX_HANDLES];

static uint64_t bs_cb_make_handle(uint32_t slot, uint32_t gen) {
    return (((uint64_t)gen) << 32u) | (uint64_t)(slot + 1u);
}

static bool bs_cb_lookup_locked(uint64_t handle, uint32_t *out_slot) {
    if (handle == 0u) {
        return false;
    }
    uint32_t raw_slot = (uint32_t)(handle & 0xFFFFFFFFu);
    uint32_t gen = (uint32_t)(handle >> 32u);
    if (raw_slot == 0u || gen == 0u) {
        return false;
    }
    uint32_t slot = raw_slot - 1u;
    if (slot >= BS_CLIPBOARD_LIVE_MAX_HANDLES) {
        return false;
    }
    if (!g_slot_used[slot] || g_slot_gen[slot] != gen || g_slot_pb[slot] == nil) {
        return false;
    }
    *out_slot = slot;
    return true;
}

static NSString *bs_cb_decode_uti(const uint8_t *uti, size_t uti_len) {
    if (uti == NULL || uti_len == 0u || uti_len > BS_CLIPBOARD_LIVE_MAX_UTI_LEN) {
        bs_cb_set_error("UTI pointer is null or length %zu is out of bounds", uti_len);
        return nil;
    }
    for (size_t i = 0u; i < uti_len; i++) {
        uint8_t b = uti[i];
        if (b < 0x20u || b == 0x7Fu) {
            bs_cb_set_error("UTI contains control byte at index %zu", i);
            return nil;
        }
    }
    NSString *s = [[NSString alloc] initWithBytes:uti
                                           length:(NSUInteger)uti_len
                                         encoding:NSUTF8StringEncoding];
    if (s == nil || s.length == 0u) {
        bs_cb_set_error("UTI is not valid non-empty UTF-8");
        return nil;
    }
    return s;
}

int64_t bs_clipboard_live_general_change_count(void) {
    bs_cb_clear_error();
    @autoreleasepool {
        NSPasteboard *pb = [NSPasteboard generalPasteboard];
        if (pb == nil) {
            bs_cb_set_error("generalPasteboard returned nil");
            return -BS_CLIPBOARD_LIVE_ERR_OS;
        }
        return (int64_t)pb.changeCount;
    }
}

int32_t bs_clipboard_live_general_type_count(void) {
    bs_cb_clear_error();
    @autoreleasepool {
        NSPasteboard *pb = [NSPasteboard generalPasteboard];
        if (pb == nil) {
            bs_cb_set_error("generalPasteboard returned nil");
            return -BS_CLIPBOARD_LIVE_ERR_OS;
        }
        NSArray<NSPasteboardType> *types = pb.types;
        return types != nil ? (int32_t)types.count : 0;
    }
}

int32_t bs_clipboard_live_open_unique(uint64_t *out_handle) {
    bs_cb_clear_error();
    if (out_handle == NULL) {
        bs_cb_set_error("out_handle is null");
        return -BS_CLIPBOARD_LIVE_ERR_INVALID;
    }
    *out_handle = 0u;
    @autoreleasepool {
        NSPasteboard *pb = [NSPasteboard pasteboardWithUniqueName];
        if (pb == nil) {
            bs_cb_set_error("pasteboardWithUniqueName returned nil");
            return -BS_CLIPBOARD_LIVE_ERR_OS;
        }
        [pb clearContents];
        pthread_mutex_lock(&g_table_mu);
        uint32_t chosen = BS_CLIPBOARD_LIVE_MAX_HANDLES;
        for (uint32_t i = 0u; i < BS_CLIPBOARD_LIVE_MAX_HANDLES; i++) {
            if (!g_slot_used[i]) {
                chosen = i;
                break;
            }
        }
        if (chosen >= BS_CLIPBOARD_LIVE_MAX_HANDLES) {
            pthread_mutex_unlock(&g_table_mu);
            [pb releaseGlobally];
            bs_cb_set_error("clipboard handle table is full");
            return -BS_CLIPBOARD_LIVE_ERR_NO_SLOTS;
        }
        uint32_t next_gen = g_slot_gen[chosen] + 1u;
        if (next_gen == 0u) {
            next_gen = 1u;
        }
        g_slot_gen[chosen] = next_gen;
        g_slot_used[chosen] = true;
        g_slot_pb[chosen] = pb;
        *out_handle = bs_cb_make_handle(chosen, next_gen);
        pthread_mutex_unlock(&g_table_mu);
        return BS_CLIPBOARD_LIVE_OK;
    }
}

int32_t bs_clipboard_live_close(uint64_t handle) {
    bs_cb_clear_error();
    NSPasteboard *pb = nil;
    pthread_mutex_lock(&g_table_mu);
    uint32_t slot = 0u;
    if (!bs_cb_lookup_locked(handle, &slot)) {
        pthread_mutex_unlock(&g_table_mu);
        bs_cb_set_error("invalid or already-closed pasteboard handle");
        return -BS_CLIPBOARD_LIVE_ERR_STATE;
    }
    pb = g_slot_pb[slot];
    g_slot_pb[slot] = nil;
    g_slot_used[slot] = false;
    g_slot_gen[slot] = g_slot_gen[slot] + 1u;
    if (g_slot_gen[slot] == 0u) {
        g_slot_gen[slot] = 1u;
    }
    pthread_mutex_unlock(&g_table_mu);
    @autoreleasepool {
        [pb releaseGlobally];
        pb = nil;
    }
    return BS_CLIPBOARD_LIVE_OK;
}

int32_t bs_clipboard_live_clear(uint64_t handle) {
    bs_cb_clear_error();
    @autoreleasepool {
        pthread_mutex_lock(&g_table_mu);
        uint32_t slot = 0u;
        if (!bs_cb_lookup_locked(handle, &slot)) {
            pthread_mutex_unlock(&g_table_mu);
            bs_cb_set_error("invalid or closed pasteboard handle");
            return -BS_CLIPBOARD_LIVE_ERR_STATE;
        }
        [g_slot_pb[slot] clearContents];
        pthread_mutex_unlock(&g_table_mu);
        return BS_CLIPBOARD_LIVE_OK;
    }
}

int32_t bs_clipboard_live_change_count(uint64_t handle, int64_t *out_count) {
    bs_cb_clear_error();
    if (out_count == NULL) {
        bs_cb_set_error("out_count is null");
        return -BS_CLIPBOARD_LIVE_ERR_INVALID;
    }
    *out_count = 0;
    @autoreleasepool {
        pthread_mutex_lock(&g_table_mu);
        uint32_t slot = 0u;
        if (!bs_cb_lookup_locked(handle, &slot)) {
            pthread_mutex_unlock(&g_table_mu);
            bs_cb_set_error("invalid or closed pasteboard handle");
            return -BS_CLIPBOARD_LIVE_ERR_STATE;
        }
        *out_count = (int64_t)g_slot_pb[slot].changeCount;
        pthread_mutex_unlock(&g_table_mu);
        return BS_CLIPBOARD_LIVE_OK;
    }
}

int32_t bs_clipboard_live_set_bytes(
    uint64_t handle,
    const uint8_t *uti,
    size_t uti_len,
    const uint8_t *data,
    size_t data_len) {
    bs_cb_clear_error();
    if (data_len > (size_t)BS_CLIPBOARD_LIVE_MAX_BYTES) {
        bs_cb_set_error("payload length %zu exceeds max %u", data_len, BS_CLIPBOARD_LIVE_MAX_BYTES);
        return -BS_CLIPBOARD_LIVE_ERR_INVALID;
    }
    if (data == NULL && data_len > 0u) {
        bs_cb_set_error("data pointer is null for non-empty payload");
        return -BS_CLIPBOARD_LIVE_ERR_INVALID;
    }
    @autoreleasepool {
        NSString *type_str = bs_cb_decode_uti(uti, uti_len);
        if (type_str == nil) {
            return -BS_CLIPBOARD_LIVE_ERR_INVALID;
        }
        NSData *nsdata = data_len == 0u
            ? [NSData data]
            : [NSData dataWithBytes:data length:(NSUInteger)data_len];
        if (nsdata == nil) {
            bs_cb_set_error("failed to allocate NSData payload");
            return -BS_CLIPBOARD_LIVE_ERR_OS;
        }
        pthread_mutex_lock(&g_table_mu);
        uint32_t slot = 0u;
        if (!bs_cb_lookup_locked(handle, &slot)) {
            pthread_mutex_unlock(&g_table_mu);
            bs_cb_set_error("invalid or closed pasteboard handle");
            return -BS_CLIPBOARD_LIVE_ERR_STATE;
        }
        NSPasteboard *pb = g_slot_pb[slot];
        NSArray<NSPasteboardType> *existing = pb.types;
        if (existing == nil || ![existing containsObject:type_str]) {
            [pb addTypes:@[type_str] owner:nil];
        }
        BOOL ok = [pb setData:nsdata forType:type_str];
        pthread_mutex_unlock(&g_table_mu);
        if (!ok) {
            bs_cb_set_error("NSPasteboard setData:forType: returned NO");
            return -BS_CLIPBOARD_LIVE_ERR_OS;
        }
        return BS_CLIPBOARD_LIVE_OK;
    }
}

int32_t bs_clipboard_live_get_bytes(
    uint64_t handle,
    const uint8_t *uti,
    size_t uti_len,
    uint8_t *out,
    size_t cap,
    uint64_t *out_len) {
    bs_cb_clear_error();
    if (out_len == NULL) {
        bs_cb_set_error("out_len is null");
        return -BS_CLIPBOARD_LIVE_ERR_INVALID;
    }
    *out_len = 0u;
    if (out == NULL && cap > 0u) {
        bs_cb_set_error("output buffer is null for non-zero capacity");
        return -BS_CLIPBOARD_LIVE_ERR_INVALID;
    }
    @autoreleasepool {
        NSString *type_str = bs_cb_decode_uti(uti, uti_len);
        if (type_str == nil) {
            return -BS_CLIPBOARD_LIVE_ERR_INVALID;
        }
        pthread_mutex_lock(&g_table_mu);
        uint32_t slot = 0u;
        if (!bs_cb_lookup_locked(handle, &slot)) {
            pthread_mutex_unlock(&g_table_mu);
            bs_cb_set_error("invalid or closed pasteboard handle");
            return -BS_CLIPBOARD_LIVE_ERR_STATE;
        }
        NSData *nsdata = [g_slot_pb[slot] dataForType:type_str];
        pthread_mutex_unlock(&g_table_mu);
        if (nsdata == nil) {
            bs_cb_set_error("requested UTI is not present on pasteboard");
            return -BS_CLIPBOARD_LIVE_ERR_NOT_FOUND;
        }
        NSUInteger n = nsdata.length;
        if (n > (NSUInteger)BS_CLIPBOARD_LIVE_MAX_BYTES) {
            bs_cb_set_error("pasteboard payload length %lu exceeds max %u",
                            (unsigned long)n, BS_CLIPBOARD_LIVE_MAX_BYTES);
            return -BS_CLIPBOARD_LIVE_ERR_RANGE;
        }
        *out_len = (uint64_t)n;
        if ((size_t)n > cap) {
            bs_cb_set_error("output buffer capacity %zu too small for payload length %lu",
                            cap, (unsigned long)n);
            return -BS_CLIPBOARD_LIVE_ERR_RANGE;
        }
        if (n > 0u && nsdata.bytes != NULL) {
            memcpy(out, nsdata.bytes, (size_t)n);
        }
        return BS_CLIPBOARD_LIVE_OK;
    }
}

int32_t bs_clipboard_live_has_type(
    uint64_t handle,
    const uint8_t *uti,
    size_t uti_len) {
    bs_cb_clear_error();
    @autoreleasepool {
        NSString *type_str = bs_cb_decode_uti(uti, uti_len);
        if (type_str == nil) {
            return -BS_CLIPBOARD_LIVE_ERR_INVALID;
        }
        pthread_mutex_lock(&g_table_mu);
        uint32_t slot = 0u;
        if (!bs_cb_lookup_locked(handle, &slot)) {
            pthread_mutex_unlock(&g_table_mu);
            bs_cb_set_error("invalid or closed pasteboard handle");
            return -BS_CLIPBOARD_LIVE_ERR_STATE;
        }
        NSArray<NSPasteboardType> *types = g_slot_pb[slot].types;
        BOOL present = types != nil && [types containsObject:type_str];
        pthread_mutex_unlock(&g_table_mu);
        return present ? 1 : 0;
    }
}

int32_t bs_clipboard_live_type_count(uint64_t handle) {
    bs_cb_clear_error();
    @autoreleasepool {
        pthread_mutex_lock(&g_table_mu);
        uint32_t slot = 0u;
        if (!bs_cb_lookup_locked(handle, &slot)) {
            pthread_mutex_unlock(&g_table_mu);
            bs_cb_set_error("invalid or closed pasteboard handle");
            return -BS_CLIPBOARD_LIVE_ERR_STATE;
        }
        NSArray<NSPasteboardType> *types = g_slot_pb[slot].types;
        int32_t count = types != nil ? (int32_t)types.count : 0;
        pthread_mutex_unlock(&g_table_mu);
        return count;
    }
}

#else

int64_t bs_clipboard_live_general_change_count(void) {
    bs_cb_set_error("NSPasteboard is unavailable on this platform");
    return -BS_CLIPBOARD_LIVE_ERR_UNSUPPORTED;
}

int32_t bs_clipboard_live_general_type_count(void) {
    bs_cb_set_error("NSPasteboard is unavailable on this platform");
    return -BS_CLIPBOARD_LIVE_ERR_UNSUPPORTED;
}

int32_t bs_clipboard_live_open_unique(uint64_t *out_handle) {
    if (out_handle != NULL) {
        *out_handle = 0u;
    }
    bs_cb_set_error("NSPasteboard is unavailable on this platform");
    return -BS_CLIPBOARD_LIVE_ERR_UNSUPPORTED;
}

int32_t bs_clipboard_live_close(uint64_t handle) {
    (void)handle;
    bs_cb_set_error("NSPasteboard is unavailable on this platform");
    return -BS_CLIPBOARD_LIVE_ERR_UNSUPPORTED;
}

int32_t bs_clipboard_live_clear(uint64_t handle) {
    (void)handle;
    bs_cb_set_error("NSPasteboard is unavailable on this platform");
    return -BS_CLIPBOARD_LIVE_ERR_UNSUPPORTED;
}

int32_t bs_clipboard_live_change_count(uint64_t handle, int64_t *out_count) {
    (void)handle;
    if (out_count != NULL) {
        *out_count = 0;
    }
    bs_cb_set_error("NSPasteboard is unavailable on this platform");
    return -BS_CLIPBOARD_LIVE_ERR_UNSUPPORTED;
}

int32_t bs_clipboard_live_set_bytes(
    uint64_t handle,
    const uint8_t *uti,
    size_t uti_len,
    const uint8_t *data,
    size_t data_len) {
    (void)handle;
    (void)uti;
    (void)uti_len;
    (void)data;
    (void)data_len;
    bs_cb_set_error("NSPasteboard is unavailable on this platform");
    return -BS_CLIPBOARD_LIVE_ERR_UNSUPPORTED;
}

int32_t bs_clipboard_live_get_bytes(
    uint64_t handle,
    const uint8_t *uti,
    size_t uti_len,
    uint8_t *out,
    size_t cap,
    uint64_t *out_len) {
    (void)handle;
    (void)uti;
    (void)uti_len;
    (void)out;
    (void)cap;
    if (out_len != NULL) {
        *out_len = 0u;
    }
    bs_cb_set_error("NSPasteboard is unavailable on this platform");
    return -BS_CLIPBOARD_LIVE_ERR_UNSUPPORTED;
}

int32_t bs_clipboard_live_has_type(
    uint64_t handle,
    const uint8_t *uti,
    size_t uti_len) {
    (void)handle;
    (void)uti;
    (void)uti_len;
    bs_cb_set_error("NSPasteboard is unavailable on this platform");
    return -BS_CLIPBOARD_LIVE_ERR_UNSUPPORTED;
}

int32_t bs_clipboard_live_type_count(uint64_t handle) {
    (void)handle;
    bs_cb_set_error("NSPasteboard is unavailable on this platform");
    return -BS_CLIPBOARD_LIVE_ERR_UNSUPPORTED;
}

#endif
