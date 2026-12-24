#pragma once
/* Real macOS CoreMIDI read-only enumeration and client lifecycle shim for bs_midi_live. */

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum {
    BS_MIDI_LIVE_OK = 0,
    BS_MIDI_LIVE_ERR_INVALID = 1,
    BS_MIDI_LIVE_ERR_RANGE = 2,
    BS_MIDI_LIVE_ERR_OS = 3,
    BS_MIDI_LIVE_ERR_STATE = 4,
    BS_MIDI_LIVE_ERR_UNSUPPORTED = 5,
};

uint64_t bs_midi_live_last_error(uint8_t *buf, size_t len);

int32_t bs_midi_live_source_count(void);
int32_t bs_midi_live_source_info(
    uint32_t index,
    int32_t *out_uid,
    uint8_t *out_name,
    size_t name_cap);

int32_t bs_midi_live_dest_count(void);
int32_t bs_midi_live_dest_info(
    uint32_t index,
    int32_t *out_uid,
    uint8_t *out_name,
    size_t name_cap);

int32_t bs_midi_live_client_open(
    const uint8_t *name,
    size_t name_len,
    uint64_t *out_handle);
int32_t bs_midi_live_client_close(uint64_t handle);

#ifdef __cplusplus
}
#endif
