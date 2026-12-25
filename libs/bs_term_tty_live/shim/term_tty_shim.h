// SPDX-License-Identifier: MIT
#pragma once

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum {
    BS_TTY_LIVE_OK = 0,
    BS_TTY_LIVE_ERR_INVALID = 1,
    BS_TTY_LIVE_ERR_RANGE = 2,
    BS_TTY_LIVE_ERR_OS = 3,
    BS_TTY_LIVE_ERR_STATE = 4,
    BS_TTY_LIVE_ERR_TIMEOUT = 5,
    BS_TTY_LIVE_ERR_NO_SLOTS = 6,
    BS_TTY_LIVE_ERR_UNSUPPORTED = 7,
};

uint64_t bs_term_tty_live_last_error(uint8_t *buf, size_t len);

int32_t bs_term_tty_live_isatty(int32_t fd);
int32_t bs_term_tty_live_fd_winsize(
    int32_t fd,
    uint32_t *out_cols,
    uint32_t *out_rows,
    uint32_t *out_xpix,
    uint32_t *out_ypix);
int32_t bs_term_tty_live_peak_rss_bytes(uint64_t *out_bytes);

int32_t bs_term_tty_live_pty_open(
    uint32_t cols,
    uint32_t rows,
    uint64_t *out_master_handle,
    uint64_t *out_slave_handle);
int32_t bs_term_tty_live_pty_isatty(uint64_t handle);
int32_t bs_term_tty_live_pty_winsize(
    uint64_t handle,
    uint32_t *out_cols,
    uint32_t *out_rows,
    uint32_t *out_xpix,
    uint32_t *out_ypix);
int32_t bs_term_tty_live_pty_set_winsize(uint64_t handle, uint32_t cols, uint32_t rows);
int32_t bs_term_tty_live_pty_write(uint64_t handle, const uint8_t *bytes, size_t len);
int32_t bs_term_tty_live_pty_read(uint64_t handle, uint8_t *out, size_t cap, int32_t timeout_ms);
int32_t bs_term_tty_live_pty_exchange(
    uint64_t writer_handle,
    uint64_t reader_handle,
    const uint8_t *tx,
    size_t tx_len,
    uint8_t *rx,
    size_t rx_cap,
    int32_t timeout_ms);
int32_t bs_term_tty_live_pty_close(uint64_t handle);

#ifdef __cplusplus
}
#endif
