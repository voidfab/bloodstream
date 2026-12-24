#if defined(__APPLE__)
#define _DARWIN_C_SOURCE
#define __STDC_WANT_LIB_EXT1__ 1
#elif defined(__linux__)
#define _GNU_SOURCE
#else
#define _POSIX_C_SOURCE 200809L
#endif

#include "keychain_live_shim.h"

#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#if defined(__linux__)
#include <sys/random.h>
#endif

#define BS_KL_MAX_PATH_BYTES 4096u
#define BS_KL_MAX_DATA_BYTES (16u * 1024u * 1024u)
#define BS_KL_MAX_CSPRNG_BYTES (1u * 1024u * 1024u)
#define BS_KL_ERR_BUF_SIZE 512u
#define BS_KL_TMP_SUFFIX_CAP 64u

static _Thread_local char g_last_error[BS_KL_ERR_BUF_SIZE];
static _Thread_local size_t g_last_error_len = 0u;

static void bs_kl_clear_error(void) {
    g_last_error[0] = '\0';
    g_last_error_len = 0u;
}

static void bs_kl_set_error(const char *fmt, ...) {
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

static bool bs_kl_has_traversal(const uint8_t *path, size_t len) {
    size_t i = 0u;
    while (i < len) {
        size_t start = i;
        while (i < len && path[i] != (uint8_t)'/') {
            i++;
        }
        if (i - start == 2u && path[start] == (uint8_t)'.' && path[start + 1u] == (uint8_t)'.') {
            return true;
        }
        if (i < len && path[i] == (uint8_t)'/') {
            i++;
        }
    }
    return false;
}

static int32_t bs_kl_validate_path(const uint8_t *path, size_t path_len, char *out_cpath, size_t out_cap) {
    if (path == NULL) {
        bs_kl_set_error("path pointer is null");
        return BS_KEYCHAIN_LIVE_ERR_INVALID;
    }
    if (path_len == 0u || path_len > BS_KL_MAX_PATH_BYTES || path_len + 1u > out_cap) {
        bs_kl_set_error("path length out of bounds");
        return BS_KEYCHAIN_LIVE_ERR_RANGE;
    }
    for (size_t i = 0u; i < path_len; i++) {
        uint8_t b = path[i];
        if (b == 0u || b == (uint8_t)'\r' || b == (uint8_t)'\n') {
            bs_kl_set_error("path contains forbidden control byte");
            return BS_KEYCHAIN_LIVE_ERR_INVALID;
        }
    }
    if (bs_kl_has_traversal(path, path_len)) {
        bs_kl_set_error("path contains traversal segment");
        return BS_KEYCHAIN_LIVE_ERR_INVALID;
    }
    memcpy(out_cpath, path, path_len);
    out_cpath[path_len] = '\0';
    return BS_KEYCHAIN_LIVE_OK;
}

uint64_t bs_keychain_live_last_error(uint8_t *buf, size_t len) {
    if (buf != NULL && len > 0u && g_last_error_len > 0u) {
        size_t n = g_last_error_len < len ? g_last_error_len : len;
        memcpy(buf, g_last_error, n);
    }
    return (uint64_t)g_last_error_len;
}

int32_t bs_keychain_live_csprng_fill(uint8_t *out, size_t len) {
    bs_kl_clear_error();
    if (out == NULL) {
        bs_kl_set_error("csprng output pointer is null");
        return BS_KEYCHAIN_LIVE_ERR_INVALID;
    }
    if (len == 0u || len > BS_KL_MAX_CSPRNG_BYTES) {
        bs_kl_set_error("csprng length out of bounds");
        return BS_KEYCHAIN_LIVE_ERR_RANGE;
    }
#if defined(__APPLE__) || defined(__FreeBSD__) || defined(__OpenBSD__) || defined(__NetBSD__)
    arc4random_buf(out, len);
    return BS_KEYCHAIN_LIVE_OK;
#elif defined(__linux__)
    size_t off = 0u;
    while (off < len) {
        ssize_t n = getrandom(out + off, len - off, 0u);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            bs_kl_set_error("getrandom failed: %s", strerror(errno));
            return BS_KEYCHAIN_LIVE_ERR_OS;
        }
        if (n == 0) {
            bs_kl_set_error("getrandom returned zero bytes");
            return BS_KEYCHAIN_LIVE_ERR_OS;
        }
        off += (size_t)n;
    }
    return BS_KEYCHAIN_LIVE_OK;
#else
    (void)out;
    (void)len;
    bs_kl_set_error("OS CSPRNG not supported on this platform");
    return BS_KEYCHAIN_LIVE_ERR_UNSUPPORTED;
#endif
}

int32_t bs_keychain_live_write_atomic_0600(
    const uint8_t *path,
    size_t path_len,
    const uint8_t *data,
    size_t data_len) {
    bs_kl_clear_error();
    if (data_len > BS_KL_MAX_DATA_BYTES) {
        bs_kl_set_error("vault data exceeds maximum size");
        return BS_KEYCHAIN_LIVE_ERR_RANGE;
    }
    if (data_len > 0u && data == NULL) {
        bs_kl_set_error("vault data pointer is null");
        return BS_KEYCHAIN_LIVE_ERR_INVALID;
    }

    char target[BS_KL_MAX_PATH_BYTES + 1u];
    int32_t vrc = bs_kl_validate_path(path, path_len, target, sizeof(target));
    if (vrc != BS_KEYCHAIN_LIVE_OK) {
        return vrc;
    }
    if (target[path_len - 1u] == '/') {
        bs_kl_set_error("target path must not end with slash");
        return BS_KEYCHAIN_LIVE_ERR_INVALID;
    }

    uint8_t rand_bytes[8];
    int32_t rrc = bs_keychain_live_csprng_fill(rand_bytes, sizeof(rand_bytes));
    if (rrc != BS_KEYCHAIN_LIVE_OK) {
        return rrc;
    }

    char tmp_path[BS_KL_MAX_PATH_BYTES + BS_KL_TMP_SUFFIX_CAP];
    int tn = snprintf(
        tmp_path,
        sizeof(tmp_path),
        "%s.tmp.%lu.%02x%02x%02x%02x%02x%02x%02x%02x",
        target,
        (unsigned long)getpid(),
        rand_bytes[0],
        rand_bytes[1],
        rand_bytes[2],
        rand_bytes[3],
        rand_bytes[4],
        rand_bytes[5],
        rand_bytes[6],
        rand_bytes[7]);
    if (tn <= 0 || (size_t)tn >= sizeof(tmp_path)) {
        bs_kl_set_error("temp path formatting failed");
        return BS_KEYCHAIN_LIVE_ERR_RANGE;
    }

    int fd = open(tmp_path, O_CREAT | O_WRONLY | O_TRUNC | O_NOFOLLOW, 0600);
    if (fd < 0) {
        bs_kl_set_error("open temp file failed: %s", strerror(errno));
        return BS_KEYCHAIN_LIVE_ERR_OS;
    }

    if (fchmod(fd, 0600) != 0) {
        int saved = errno;
        close(fd);
        unlink(tmp_path);
        bs_kl_set_error("fchmod(0600) failed: %s", strerror(saved));
        return BS_KEYCHAIN_LIVE_ERR_OS;
    }

    size_t written = 0u;
    while (written < data_len) {
        ssize_t n = write(fd, data + written, data_len - written);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            int saved = errno;
            close(fd);
            unlink(tmp_path);
            bs_kl_set_error("write failed: %s", strerror(saved));
            return BS_KEYCHAIN_LIVE_ERR_OS;
        }
        if (n == 0) {
            close(fd);
            unlink(tmp_path);
            bs_kl_set_error("write returned zero bytes");
            return BS_KEYCHAIN_LIVE_ERR_OS;
        }
        written += (size_t)n;
    }

    if (fsync(fd) != 0) {
        int saved = errno;
        close(fd);
        unlink(tmp_path);
        bs_kl_set_error("fsync failed: %s", strerror(saved));
        return BS_KEYCHAIN_LIVE_ERR_OS;
    }

    if (close(fd) != 0) {
        int saved = errno;
        unlink(tmp_path);
        bs_kl_set_error("close failed: %s", strerror(saved));
        return BS_KEYCHAIN_LIVE_ERR_OS;
    }

    if (rename(tmp_path, target) != 0) {
        int saved = errno;
        unlink(tmp_path);
        bs_kl_set_error("atomic rename failed: %s", strerror(saved));
        return BS_KEYCHAIN_LIVE_ERR_OS;
    }

    return BS_KEYCHAIN_LIVE_OK;
}

int32_t bs_keychain_live_file_mode(
    const uint8_t *path,
    size_t path_len,
    uint32_t *out_mode) {
    bs_kl_clear_error();
    if (out_mode == NULL) {
        bs_kl_set_error("out_mode pointer is null");
        return BS_KEYCHAIN_LIVE_ERR_INVALID;
    }

    char target[BS_KL_MAX_PATH_BYTES + 1u];
    int32_t vrc = bs_kl_validate_path(path, path_len, target, sizeof(target));
    if (vrc != BS_KEYCHAIN_LIVE_OK) {
        return vrc;
    }

    struct stat st;
    if (lstat(target, &st) != 0) {
        bs_kl_set_error("lstat failed: %s", strerror(errno));
        return BS_KEYCHAIN_LIVE_ERR_OS;
    }

    *out_mode = (uint32_t)(st.st_mode & 07777u);
    return BS_KEYCHAIN_LIVE_OK;
}

void bs_keychain_live_secure_zero(uint8_t *buf, size_t len) {
    if (buf == NULL || len == 0u) {
        return;
    }
#if defined(__STDC_LIB_EXT1__)
    (void)memset_s(buf, len, 0, len);
#else
    volatile uint8_t *p = (volatile uint8_t *)buf;
    for (size_t i = 0u; i < len; i++) {
        p[i] = 0u;
    }
#endif
}
