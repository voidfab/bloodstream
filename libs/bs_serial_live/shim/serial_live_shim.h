#pragma once
/* Real POSIX termios serial/UART + kernel PTY loopback C shim for bs_serial_live. */

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum {
    BS_SERIAL_LIVE_OK = 0,
    BS_SERIAL_LIVE_ERR_INVALID = 1,
    BS_SERIAL_LIVE_ERR_RANGE = 2,
    BS_SERIAL_LIVE_ERR_OS = 3,
    BS_SERIAL_LIVE_ERR_PERMISSION = 4,
    BS_SERIAL_LIVE_ERR_STATE = 5,
    BS_SERIAL_LIVE_ERR_TIMEOUT = 6,
    BS_SERIAL_LIVE_ERR_NO_SLOTS = 7,
    BS_SERIAL_LIVE_ERR_UNSUPPORTED = 8,
};

uint64_t bs_serial_live_last_error(uint8_t *buf, size_t len);

int32_t bs_serial_live_port_count(void);
int32_t bs_serial_live_port_name(uint32_t index, uint8_t *out_name, size_t name_cap);

int32_t bs_serial_live_open(
    const uint8_t *path,
    size_t path_len,
    uint32_t baud,
    uint64_t *out_handle);
int32_t bs_serial_live_write(uint64_t handle, const uint8_t *bytes, size_t len);
int32_t bs_serial_live_read(uint64_t handle, uint8_t *out, size_t cap, int32_t timeout_ms);
int32_t bs_serial_live_close(uint64_t handle);

int32_t bs_serial_live_pty_open(
    uint64_t *out_master_handle,
    uint64_t *out_slave_handle,
    uint8_t *out_slave_name,
    size_t name_cap);

#ifdef __cplusplus
}
#endif
