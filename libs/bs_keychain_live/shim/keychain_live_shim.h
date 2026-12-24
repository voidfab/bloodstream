#pragma once
/* POSIX/Darwin CSPRNG, atomic 0600 file writer, lstat mode reader, and secure wipe shim. */

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum {
    BS_KEYCHAIN_LIVE_OK = 0,
    BS_KEYCHAIN_LIVE_ERR_INVALID = 1,
    BS_KEYCHAIN_LIVE_ERR_RANGE = 2,
    BS_KEYCHAIN_LIVE_ERR_OS = 3,
    BS_KEYCHAIN_LIVE_ERR_NO_MEM = 4,
    BS_KEYCHAIN_LIVE_ERR_UNSUPPORTED = 5,
};

uint64_t bs_keychain_live_last_error(uint8_t *buf, size_t len);
int32_t bs_keychain_live_csprng_fill(uint8_t *out, size_t len);
int32_t bs_keychain_live_write_atomic_0600(
    const uint8_t *path,
    size_t path_len,
    const uint8_t *data,
    size_t data_len);
int32_t bs_keychain_live_file_mode(
    const uint8_t *path,
    size_t path_len,
    uint32_t *out_mode);
void bs_keychain_live_secure_zero(uint8_t *buf, size_t len);

#ifdef __cplusplus
}
#endif
