#pragma once
/* Read-only macOS AVFoundation camera discovery ObjC ARC shim for bs_camera_live. */

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum {
    BS_CAMERA_LIVE_OK = 0,
    BS_CAMERA_LIVE_ERR_INVALID = 1,
    BS_CAMERA_LIVE_ERR_RANGE = 2,
    BS_CAMERA_LIVE_ERR_OS = 3,
    BS_CAMERA_LIVE_ERR_NO_MEM = 4,
    BS_CAMERA_LIVE_ERR_UNSUPPORTED = 5,
};

enum {
    BS_CAMERA_POS_UNSPECIFIED = 0,
    BS_CAMERA_POS_BACK = 1,
    BS_CAMERA_POS_FRONT = 2,
};

uint64_t bs_camera_live_last_error(uint8_t *buf, size_t len);

int32_t bs_camera_live_device_count(void);

int32_t bs_camera_live_device_info(
    uint32_t index,
    int32_t *out_pos,
    uint32_t *out_fmt_count,
    uint32_t *out_max_w,
    uint32_t *out_max_h,
    uint32_t *out_max_fps_x100,
    uint8_t *out_uid,
    size_t uid_cap,
    uint8_t *out_name,
    size_t name_cap);

int32_t bs_camera_live_format_info(
    uint32_t dev_index,
    uint32_t fmt_index,
    uint32_t *out_w,
    uint32_t *out_h,
    uint32_t *out_min_fps_x100,
    uint32_t *out_max_fps_x100,
    uint32_t *out_fourcc);

#ifdef __cplusplus
}
#endif
