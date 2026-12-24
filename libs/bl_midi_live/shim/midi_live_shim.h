#pragma once
/* Real macOS CoreMIDI read-only enumeration and client lifecycle shim for bl_midi_live. */

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum {
    BL_MIDI_LIVE_OK = 0,
    BL_MIDI_LIVE_ERR_INVALID = 1,
    BL_MIDI_LIVE_ERR_RANGE = 2,
    BL_MIDI_LIVE_ERR_OS = 3,
    BL_MIDI_LIVE_ERR_STATE = 4,
    BL_MIDI_LIVE_ERR_UNSUPPORTED = 5,
};

uint64_t bl_midi_live_last_error(uint8_t *buf, size_t len);

int32_t bl_midi_live_source_count(void);
int32_t bl_midi_live_source_info(
    uint32_t index,
    int32_t *out_uid,
    uint8_t *out_name,
    size_t name_cap);

int32_t bl_midi_live_dest_count(void);
int32_t bl_midi_live_dest_info(
    uint32_t index,
    int32_t *out_uid,
    uint8_t *out_name,
    size_t name_cap);

int32_t bl_midi_live_client_open(
    const uint8_t *name,
    size_t name_len,
    uint64_t *out_handle);
int32_t bl_midi_live_client_close(uint64_t handle);

#ifdef __cplusplus
}
#endif
