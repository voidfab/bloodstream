#include "camera_live_shim.h"

#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#if defined(__APPLE__)
#import <AVFoundation/AVFoundation.h>
#import <CoreMedia/CoreMedia.h>
#import <Foundation/Foundation.h>
#include <TargetConditionals.h>
#endif

#define BL_CL_ERR_BUF_SIZE 512u
#define BL_CL_MAX_DEVICES 128u
#define BL_CL_MAX_FORMATS 256u
#define BL_CL_MAX_FPS_X100 1000000u

static _Thread_local char g_last_error[BL_CL_ERR_BUF_SIZE];
static _Thread_local size_t g_last_error_len = 0u;

static void bl_cl_clear_error(void) {
    g_last_error[0] = '\0';
    g_last_error_len = 0u;
}

static void bl_cl_set_error(const char *fmt, ...) {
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

uint64_t bl_camera_live_last_error(uint8_t *buf, size_t len) {
    if (buf != NULL && len > 0u && g_last_error_len > 0u) {
        size_t n = g_last_error_len < len ? g_last_error_len : len;
        memcpy(buf, g_last_error, n);
    }
    return (uint64_t)g_last_error_len;
}

#if defined(__APPLE__)

static uint32_t bl_cl_fps_to_x100(double fps) {
    if (!isfinite(fps) || fps <= 0.0) {
        return 0u;
    }
    double scaled = fps * 100.0;
    if (scaled >= (double)BL_CL_MAX_FPS_X100) {
        return BL_CL_MAX_FPS_X100;
    }
    long long rounded = llround(scaled);
    if (rounded <= 0) {
        return 0u;
    }
    if ((uint64_t)rounded > (uint64_t)BL_CL_MAX_FPS_X100) {
        return BL_CL_MAX_FPS_X100;
    }
    return (uint32_t)rounded;
}

static void bl_cl_copy_nsstring_utf8(NSString *value, uint8_t *dst, size_t cap) {
    if (dst == NULL || cap == 0u) {
        return;
    }
    dst[0] = 0u;
    if (value == nil) {
        return;
    }
    const char *utf8 = [value UTF8String];
    if (utf8 == NULL) {
        return;
    }
    size_t src_len = strlen(utf8);
    size_t max_copy = cap - 1u;
    size_t n = src_len < max_copy ? src_len : max_copy;
    if (src_len > max_copy) {
        while (n > 0u && (((uint8_t)utf8[n]) & 0xC0u) == 0x80u) {
            n--;
        }
    }
    if (n > 0u) {
        memcpy(dst, utf8, n);
    }
    dst[n] = 0u;
}

static int32_t bl_cl_map_position(AVCaptureDevicePosition pos) {
    switch (pos) {
    case AVCaptureDevicePositionBack:
        return BL_CAMERA_POS_BACK;
    case AVCaptureDevicePositionFront:
        return BL_CAMERA_POS_FRONT;
    default:
        return BL_CAMERA_POS_UNSPECIFIED;
    }
}

/* Read-only discovery: never requests TCC permission or starts a capture session. */
static NSArray<AVCaptureDevice *> *bl_cl_discover_devices(void) {
    NSMutableArray<AVCaptureDeviceType> *types = [NSMutableArray array];
    [types addObject:AVCaptureDeviceTypeBuiltInWideAngleCamera];
#if TARGET_OS_IOS || TARGET_OS_MACCATALYST
    [types addObject:AVCaptureDeviceTypeBuiltInUltraWideCamera];
#endif
    if (@available(macOS 14.0, iOS 17.0, macCatalyst 17.0, *)) {
        [types addObject:AVCaptureDeviceTypeExternal];
#if !TARGET_OS_IOS
        [types addObject:AVCaptureDeviceTypeContinuityCamera];
#endif
    } else {
#if TARGET_OS_OSX && !TARGET_OS_MACCATALYST
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
        [types addObject:AVCaptureDeviceTypeExternalUnknown];
#pragma clang diagnostic pop
#endif
    }
    AVCaptureDeviceDiscoverySession *session =
        [AVCaptureDeviceDiscoverySession
            discoverySessionWithDeviceTypes:types
                                  mediaType:AVMediaTypeVideo
                                   position:AVCaptureDevicePositionUnspecified];
    if (session == nil || session.devices == nil) {
        return @[];
    }
    return session.devices;
}

static void bl_cl_format_metrics(
    AVCaptureDeviceFormat *fmt,
    uint32_t *out_w,
    uint32_t *out_h,
    uint32_t *out_min_fps_x100,
    uint32_t *out_max_fps_x100,
    uint32_t *out_fourcc) {
    uint32_t w = 0u;
    uint32_t h = 0u;
    uint32_t fourcc = 0u;
    CMFormatDescriptionRef desc = fmt.formatDescription;
    if (desc != NULL) {
        CMVideoDimensions dims = CMVideoFormatDescriptionGetDimensions(desc);
        if (dims.width > 0) {
            w = (uint32_t)dims.width;
        }
        if (dims.height > 0) {
            h = (uint32_t)dims.height;
        }
        fourcc = (uint32_t)CMFormatDescriptionGetMediaSubType(desc);
    }
    uint32_t min_fps = 0u;
    uint32_t max_fps = 0u;
    bool have_fps = false;
    NSArray<AVFrameRateRange *> *ranges = fmt.videoSupportedFrameRateRanges;
    if (ranges != nil) {
        for (AVFrameRateRange *r in ranges) {
            uint32_t rmin = bl_cl_fps_to_x100(r.minFrameRate);
            uint32_t rmax = bl_cl_fps_to_x100(r.maxFrameRate);
            if (!have_fps) {
                min_fps = rmin;
                max_fps = rmax;
                have_fps = true;
            } else {
                if (rmin < min_fps) {
                    min_fps = rmin;
                }
                if (rmax > max_fps) {
                    max_fps = rmax;
                }
            }
        }
    }
    *out_w = w;
    *out_h = h;
    *out_min_fps_x100 = min_fps;
    *out_max_fps_x100 = max_fps;
    *out_fourcc = fourcc;
}

int32_t bl_camera_live_device_count(void) {
    bl_cl_clear_error();
    @autoreleasepool {
        NSArray<AVCaptureDevice *> *devices = bl_cl_discover_devices();
        NSUInteger count = devices.count;
        if (count > BL_CL_MAX_DEVICES) {
            count = BL_CL_MAX_DEVICES;
        }
        return (int32_t)count;
    }
}

int32_t bl_camera_live_device_info(
    uint32_t index,
    int32_t *out_pos,
    uint32_t *out_fmt_count,
    uint32_t *out_max_w,
    uint32_t *out_max_h,
    uint32_t *out_max_fps_x100,
    uint8_t *out_uid,
    size_t uid_cap,
    uint8_t *out_name,
    size_t name_cap) {
    bl_cl_clear_error();
    if (out_pos == NULL || out_fmt_count == NULL || out_max_w == NULL ||
        out_max_h == NULL || out_max_fps_x100 == NULL ||
        out_uid == NULL || uid_cap == 0u || out_name == NULL || name_cap == 0u) {
        bl_cl_set_error("invalid null or zero-capacity output argument");
        return -BL_CAMERA_LIVE_ERR_INVALID;
    }
    @autoreleasepool {
        NSArray<AVCaptureDevice *> *devices = bl_cl_discover_devices();
        NSUInteger count = devices.count;
        if (count > BL_CL_MAX_DEVICES) {
            count = BL_CL_MAX_DEVICES;
        }
        if ((NSUInteger)index >= count) {
            bl_cl_set_error("camera device index %u out of range (count=%lu)",
                            (unsigned)index, (unsigned long)count);
            return -BL_CAMERA_LIVE_ERR_RANGE;
        }
        AVCaptureDevice *dev = devices[(NSUInteger)index];
        NSArray<AVCaptureDeviceFormat *> *formats = dev.formats;
        NSUInteger fmt_count = formats != nil ? formats.count : 0u;
        if (fmt_count > BL_CL_MAX_FORMATS) {
            fmt_count = BL_CL_MAX_FORMATS;
        }
        uint32_t max_w = 0u;
        uint32_t max_h = 0u;
        uint64_t max_area = 0u;
        uint32_t max_fps = 0u;
        for (NSUInteger i = 0u; i < fmt_count; i++) {
            uint32_t w = 0u;
            uint32_t h = 0u;
            uint32_t fmin = 0u;
            uint32_t fmax = 0u;
            uint32_t fourcc = 0u;
            bl_cl_format_metrics(formats[i], &w, &h, &fmin, &fmax, &fourcc);
            uint64_t area = (uint64_t)w * (uint64_t)h;
            if (area > max_area) {
                max_area = area;
                max_w = w;
                max_h = h;
            }
            if (fmax > max_fps) {
                max_fps = fmax;
            }
        }
        *out_pos = bl_cl_map_position(dev.position);
        *out_fmt_count = (uint32_t)fmt_count;
        *out_max_w = max_w;
        *out_max_h = max_h;
        *out_max_fps_x100 = max_fps;
        bl_cl_copy_nsstring_utf8(dev.uniqueID, out_uid, uid_cap);
        bl_cl_copy_nsstring_utf8(dev.localizedName, out_name, name_cap);
        return BL_CAMERA_LIVE_OK;
    }
}

int32_t bl_camera_live_format_info(
    uint32_t dev_index,
    uint32_t fmt_index,
    uint32_t *out_w,
    uint32_t *out_h,
    uint32_t *out_min_fps_x100,
    uint32_t *out_max_fps_x100,
    uint32_t *out_fourcc) {
    bl_cl_clear_error();
    if (out_w == NULL || out_h == NULL || out_min_fps_x100 == NULL ||
        out_max_fps_x100 == NULL || out_fourcc == NULL) {
        bl_cl_set_error("invalid null output argument");
        return -BL_CAMERA_LIVE_ERR_INVALID;
    }
    @autoreleasepool {
        NSArray<AVCaptureDevice *> *devices = bl_cl_discover_devices();
        NSUInteger count = devices.count;
        if (count > BL_CL_MAX_DEVICES) {
            count = BL_CL_MAX_DEVICES;
        }
        if ((NSUInteger)dev_index >= count) {
            bl_cl_set_error("camera device index %u out of range (count=%lu)",
                            (unsigned)dev_index, (unsigned long)count);
            return -BL_CAMERA_LIVE_ERR_RANGE;
        }
        AVCaptureDevice *dev = devices[(NSUInteger)dev_index];
        NSArray<AVCaptureDeviceFormat *> *formats = dev.formats;
        NSUInteger fmt_count = formats != nil ? formats.count : 0u;
        if (fmt_count > BL_CL_MAX_FORMATS) {
            fmt_count = BL_CL_MAX_FORMATS;
        }
        if ((NSUInteger)fmt_index >= fmt_count) {
            bl_cl_set_error("camera format index %u out of range (count=%lu)",
                            (unsigned)fmt_index, (unsigned long)fmt_count);
            return -BL_CAMERA_LIVE_ERR_RANGE;
        }
        bl_cl_format_metrics(
            formats[(NSUInteger)fmt_index],
            out_w,
            out_h,
            out_min_fps_x100,
            out_max_fps_x100,
            out_fourcc);
        return BL_CAMERA_LIVE_OK;
    }
}

#else

int32_t bl_camera_live_device_count(void) {
    bl_cl_clear_error();
    return 0;
}

int32_t bl_camera_live_device_info(
    uint32_t index,
    int32_t *out_pos,
    uint32_t *out_fmt_count,
    uint32_t *out_max_w,
    uint32_t *out_max_h,
    uint32_t *out_max_fps_x100,
    uint8_t *out_uid,
    size_t uid_cap,
    uint8_t *out_name,
    size_t name_cap) {
    (void)index;
    (void)out_pos;
    (void)out_fmt_count;
    (void)out_max_w;
    (void)out_max_h;
    (void)out_max_fps_x100;
    (void)out_uid;
    (void)uid_cap;
    (void)out_name;
    (void)name_cap;
    bl_cl_set_error("AVFoundation camera discovery is unavailable on this platform");
    return -BL_CAMERA_LIVE_ERR_UNSUPPORTED;
}

int32_t bl_camera_live_format_info(
    uint32_t dev_index,
    uint32_t fmt_index,
    uint32_t *out_w,
    uint32_t *out_h,
    uint32_t *out_min_fps_x100,
    uint32_t *out_max_fps_x100,
    uint32_t *out_fourcc) {
    (void)dev_index;
    (void)fmt_index;
    (void)out_w;
    (void)out_h;
    (void)out_min_fps_x100;
    (void)out_max_fps_x100;
    (void)out_fourcc;
    bl_cl_set_error("AVFoundation camera discovery is unavailable on this platform");
    return -BL_CAMERA_LIVE_ERR_UNSUPPORTED;
}

#endif
