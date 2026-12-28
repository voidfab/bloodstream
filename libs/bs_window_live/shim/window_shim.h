#pragma once
/* Native macOS AppKit NSWindow + CAMetalLayer + input/pointer-lock ARC shim for bs_window_live. */

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define BS_WIN_MAX_HANDLES 32u
#define BS_WIN_MIN_DIM 64u
#define BS_WIN_MAX_DIM 8192u
#define BS_WIN_MAX_TITLE_LEN 256u
#define BS_WIN_QUEUE_CAP 256u
#define BS_WIN_TEXT_CAP 128u
#define BS_WIN_MAX_DT_S 0.1
#define BS_WIN_DEFAULT_VSYNC_HZ 60.0
#define BS_WIN_KEY_ESCAPE 53u
#define BS_WIN_MAX_DISCOVER_MS 400u
#define BS_WIN_SCREEN_BUF_MAX 4096u

enum {
    BS_WIN_OK = 0,
    BS_WIN_ERR_INVALID = 1,
    BS_WIN_ERR_STATE = 2,
    BS_WIN_ERR_RANGE = 3,
    BS_WIN_ERR_NO_SLOTS = 4,
    BS_WIN_ERR_THREAD = 5,
    BS_WIN_ERR_NO_DISPLAY = 6,
    BS_WIN_ERR_OS = 7,
    BS_WIN_ERR_UNSUPPORTED = 8,
};

enum {
    BS_WIN_FLAG_VSYNC = 1u << 0,
    BS_WIN_FLAG_HIGH_DPI = 1u << 1,
    BS_WIN_FLAG_RESIZABLE = 1u << 2,
    BS_WIN_FLAG_HEADLESS = 1u << 3,
    BS_WIN_FLAG_ALL = 0x0Fu,
};

enum {
    BS_WIN_MOD_SHIFT = 1u << 0,
    BS_WIN_MOD_CTRL = 1u << 1,
    BS_WIN_MOD_ALT = 1u << 2,
    BS_WIN_MOD_META = 1u << 3,
};

enum {
    BS_WIN_EVT_NONE = 0u,
    BS_WIN_EVT_CLOSE = 1u,
    BS_WIN_EVT_RESIZE = 2u,
    BS_WIN_EVT_FOCUS_CHANGED = 3u,
    BS_WIN_EVT_POINTER_MOVE = 4u,
    BS_WIN_EVT_POINTER_BUTTON = 5u,
    BS_WIN_EVT_SCROLL = 6u,
    BS_WIN_EVT_KEY = 7u,
    BS_WIN_EVT_TEXT_INPUT = 8u,
    BS_WIN_EVT_TICK = 9u,
};

uint64_t bs_win_last_error(uint8_t *buf, size_t len);

int32_t bs_win_create(
    const uint8_t *title,
    size_t title_len,
    uint32_t width,
    uint32_t height,
    uint32_t flags,
    uint64_t *out_handle);

int32_t bs_win_show(uint64_t handle);

int32_t bs_win_layer_ptr(uint64_t handle, uint64_t *out_ptr);

int32_t bs_win_drawable_size(
    uint64_t handle,
    uint32_t *out_w,
    uint32_t *out_h,
    double *out_scale);

int32_t bs_win_set_pointer_lock(uint64_t handle, uint32_t locked);

int32_t bs_win_pointer_locked(uint64_t handle, uint32_t *out_locked);

int32_t bs_win_last_scroll_inverted(uint64_t handle, uint32_t *out_inverted);

int32_t bs_win_vsync_hz(uint64_t handle, double *out_hz);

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
    size_t text_len);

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
    uint64_t *out_text_len);

int32_t bs_win_queue_stats(uint64_t handle, uint64_t *out_len, uint64_t *out_dropped);

int32_t bs_win_destroy(uint64_t handle);

int32_t bs_win_list_screens(uint8_t *out_buf, size_t cap, uint64_t *out_len);

int32_t bs_win_discover_airplay(
    uint8_t *out_buf,
    size_t cap,
    uint32_t timeout_ms,
    uint64_t *out_len);

int32_t bs_win_toggle_external_screen(
    uint64_t handle,
    const uint8_t *pref,
    size_t pref_len,
    int32_t *out_state);

int32_t bs_win_open_display_picker(void);

#ifdef __cplusplus
}
#endif
