#pragma once
/* Real macOS AppKit NSPasteboard ObjC ARC shim for bs_clipboard_live. */

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define BS_CLIPBOARD_LIVE_MAX_BYTES (16u * 1024u * 1024u)
#define BS_CLIPBOARD_LIVE_MAX_UTI_LEN 256u
#define BS_CLIPBOARD_LIVE_MAX_HANDLES 64u

enum {
    BS_CLIPBOARD_LIVE_OK = 0,
    BS_CLIPBOARD_LIVE_ERR_INVALID = 1,
    BS_CLIPBOARD_LIVE_ERR_STATE = 2,
    BS_CLIPBOARD_LIVE_ERR_NOT_FOUND = 3,
    BS_CLIPBOARD_LIVE_ERR_RANGE = 4,
    BS_CLIPBOARD_LIVE_ERR_NO_SLOTS = 5,
    BS_CLIPBOARD_LIVE_ERR_OS = 6,
    BS_CLIPBOARD_LIVE_ERR_UNSUPPORTED = 7,
};

uint64_t bs_clipboard_live_last_error(uint8_t *buf, size_t len);

int64_t bs_clipboard_live_general_change_count(void);
int32_t bs_clipboard_live_general_type_count(void);

int32_t bs_clipboard_live_open_unique(uint64_t *out_handle);
int32_t bs_clipboard_live_close(uint64_t handle);
int32_t bs_clipboard_live_clear(uint64_t handle);
int32_t bs_clipboard_live_change_count(uint64_t handle, int64_t *out_count);
int32_t bs_clipboard_live_set_bytes(
    uint64_t handle,
    const uint8_t *uti,
    size_t uti_len,
    const uint8_t *data,
    size_t data_len);
int32_t bs_clipboard_live_get_bytes(
    uint64_t handle,
    const uint8_t *uti,
    size_t uti_len,
    uint8_t *out,
    size_t cap,
    uint64_t *out_len);
int32_t bs_clipboard_live_has_type(
    uint64_t handle,
    const uint8_t *uti,
    size_t uti_len);
int32_t bs_clipboard_live_type_count(uint64_t handle);

#ifdef __cplusplus
}
#endif
