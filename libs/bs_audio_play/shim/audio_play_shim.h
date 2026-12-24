#pragma once
/* Real macOS AudioToolbox output queue C shim for bs_audio_play. */

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum {
    BS_AUDIO_PLAY_OK = 0,
    BS_AUDIO_PLAY_ERR_INVALID = 1,
    BS_AUDIO_PLAY_ERR_RANGE = 2,
    BS_AUDIO_PLAY_ERR_OS = 3,
    BS_AUDIO_PLAY_ERR_NO_MEM = 4,
    BS_AUDIO_PLAY_ERR_STATE = 5,
    BS_AUDIO_PLAY_ERR_UNSUPPORTED = 6,
};

uint64_t bs_audio_play_last_error(uint8_t *buf, size_t len);

int32_t bs_audio_play_open(
    uint32_t device_id,
    double sample_rate,
    uint32_t channels,
    uint32_t buffer_frames,
    uint64_t *out_handle);
int32_t bs_audio_play_set_gain(uint64_t handle, float gain);
int32_t bs_audio_play_enqueue_f32(uint64_t handle, const float *samples, size_t frame_count);
int32_t bs_audio_play_enqueue_f32_samples(uint64_t handle, const float *samples, size_t sample_count);
int32_t bs_audio_play_queued_buffers(uint64_t handle);
int32_t bs_audio_play_stop(uint64_t handle);
int32_t bs_audio_play_close(uint64_t handle);

#ifdef __cplusplus
}
#endif
