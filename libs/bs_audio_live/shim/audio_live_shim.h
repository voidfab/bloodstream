#pragma once
/* Real macOS CoreAudio + AudioToolbox C shim for bs_audio_live. */

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum {
    BS_AUDIO_LIVE_OK = 0,
    BS_AUDIO_LIVE_ERR_INVALID = 1,
    BS_AUDIO_LIVE_ERR_RANGE = 2,
    BS_AUDIO_LIVE_ERR_OS = 3,
    BS_AUDIO_LIVE_ERR_NO_MEM = 4,
    BS_AUDIO_LIVE_ERR_STATE = 5,
    BS_AUDIO_LIVE_ERR_UNSUPPORTED = 6,
};

uint64_t bs_audio_live_last_error(uint8_t *buf, size_t len);

int32_t bs_audio_live_device_count(void);
int32_t bs_audio_live_device_info(
    uint32_t index,
    uint32_t *out_id,
    uint32_t *out_in_ch,
    uint32_t *out_out_ch,
    double *out_sample_rate,
    uint8_t *out_name_buf,
    size_t name_cap);
uint32_t bs_audio_live_default_input_id(void);
uint32_t bs_audio_live_default_output_id(void);

int32_t bs_audio_live_capture_open(
    uint32_t device_id,
    double sample_rate,
    uint32_t channels,
    uint64_t ring_capacity_frames,
    uint64_t *out_handle);
int32_t bs_audio_live_capture_start(uint64_t handle);
uint64_t bs_audio_live_capture_read_f32(uint64_t handle, float *out_samples, size_t out_count);
uint64_t bs_audio_live_capture_dropped_frames(uint64_t handle);
int32_t bs_audio_live_capture_stop(uint64_t handle);
int32_t bs_audio_live_capture_close(uint64_t handle);

#ifdef __cplusplus
}
#endif
