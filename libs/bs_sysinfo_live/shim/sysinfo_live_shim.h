#pragma once
/* Real macOS/POSIX host telemetry C shim for bs_sysinfo_live. */

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum {
    BS_SYSINFO_LIVE_OK = 0,
    BS_SYSINFO_LIVE_ERR_INVALID = 1,
    BS_SYSINFO_LIVE_ERR_RANGE = 2,
    BS_SYSINFO_LIVE_ERR_OS = 3,
    BS_SYSINFO_LIVE_ERR_OVERFLOW = 4,
    BS_SYSINFO_LIVE_ERR_UNSUPPORTED = 5,
};

uint64_t bs_sysinfo_live_last_error(uint8_t *buf, size_t len);

int32_t bs_sysinfo_live_cpu_count(void);
int32_t bs_sysinfo_live_loadavg(double *out_1m, double *out_5m, double *out_15m);
int32_t bs_sysinfo_live_memory(
    uint64_t *out_total_bytes,
    uint64_t *out_used_bytes,
    uint64_t *out_free_bytes);
int32_t bs_sysinfo_live_disk(
    const uint8_t *path,
    size_t path_len,
    uint64_t *out_total_bytes,
    uint64_t *out_avail_bytes);
int32_t bs_sysinfo_live_netif_count(void);
int32_t bs_sysinfo_live_netif_info(
    uint32_t index,
    uint8_t *out_name,
    size_t name_cap,
    uint64_t *out_rx_bytes,
    uint64_t *out_tx_bytes,
    uint32_t *out_is_up);
int32_t bs_sysinfo_live_cpu_ticks(
    uint64_t *out_user,
    uint64_t *out_sys,
    uint64_t *out_idle,
    uint64_t *out_nice);

#ifdef __cplusplus
}
#endif
