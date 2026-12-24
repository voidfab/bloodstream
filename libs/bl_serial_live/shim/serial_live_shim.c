#if defined(__APPLE__)
#ifndef _DARWIN_C_SOURCE
#define _DARWIN_C_SOURCE
#endif
#elif defined(__linux__)
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#else
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#endif

#include "serial_live_shim.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>

#if defined(__APPLE__)
#include <util.h>
#include <sys/ioctl.h>
#include <IOKit/serial/ioss.h>
#elif defined(__linux__)
#include <pty.h>
#endif

#define BL_SL_MAX_HANDLES 64u
#define BL_SL_MAX_ENUM_PORTS 128u
#define BL_SL_MAX_PATH_LEN 256u
#define BL_SL_MAX_TIMEOUT_MS 60000
#define BL_SL_ERR_BUF_SIZE 512u
#define BL_SL_DEFAULT_PTY_BAUD 115200u

typedef struct {
    bool used;
    int fd;
    uint32_t generation;
    uint32_t baud;
    bool is_pty;
} bl_sl_slot_t;

static pthread_mutex_t g_table_mu = PTHREAD_MUTEX_INITIALIZER;
static bl_sl_slot_t g_slots[BL_SL_MAX_HANDLES];
static uint32_t g_next_gen = 1u;

static _Thread_local char g_last_error[BL_SL_ERR_BUF_SIZE];
static _Thread_local size_t g_last_error_len = 0u;

static void bl_sl_clear_error(void) {
    g_last_error[0] = '\0';
    g_last_error_len = 0u;
}

static void bl_sl_set_error(const char *fmt, ...) {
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

uint64_t bl_serial_live_last_error(uint8_t *buf, size_t len) {
    if (buf != NULL && len > 0u && g_last_error_len > 0u) {
        size_t n = g_last_error_len < len ? g_last_error_len : len;
        memcpy(buf, g_last_error, n);
    }
    return (uint64_t)g_last_error_len;
}

static uint64_t bl_sl_make_handle(uint32_t slot_idx, uint32_t gen) {
    return ((uint64_t)gen << 32) | (uint64_t)(slot_idx + 1u);
}

static bool bl_sl_parse_handle(uint64_t handle, uint32_t *out_idx, uint32_t *out_gen) {
    uint32_t low = (uint32_t)(handle & 0xFFFFFFFFu);
    uint32_t gen = (uint32_t)(handle >> 32);
    if (gen == 0u || low == 0u || low > BL_SL_MAX_HANDLES) {
        return false;
    }
    *out_idx = low - 1u;
    *out_gen = gen;
    return true;
}

static int32_t bl_sl_slot_alloc_locked(int fd, uint32_t baud, bool is_pty, uint64_t *out_handle) {
    for (uint32_t i = 0u; i < BL_SL_MAX_HANDLES; i++) {
        if (!g_slots[i].used) {
            uint32_t gen = g_next_gen++;
            if (g_next_gen == 0u) {
                g_next_gen = 1u;
            }
            g_slots[i].used = true;
            g_slots[i].fd = fd;
            g_slots[i].generation = gen;
            g_slots[i].baud = baud;
            g_slots[i].is_pty = is_pty;
            *out_handle = bl_sl_make_handle(i, gen);
            return BL_SERIAL_LIVE_OK;
        }
    }
    bl_sl_set_error("serial handle table exhausted (max %u)", (unsigned)BL_SL_MAX_HANDLES);
    return -BL_SERIAL_LIVE_ERR_NO_SLOTS;
}

static int32_t bl_sl_lookup_fd(uint64_t handle, int *out_fd) {
    uint32_t idx = 0u;
    uint32_t gen = 0u;
    if (!bl_sl_parse_handle(handle, &idx, &gen)) {
        bl_sl_set_error("invalid serial handle");
        return -BL_SERIAL_LIVE_ERR_STATE;
    }
    pthread_mutex_lock(&g_table_mu);
    if (!g_slots[idx].used || g_slots[idx].generation != gen || g_slots[idx].fd < 0) {
        pthread_mutex_unlock(&g_table_mu);
        bl_sl_set_error("serial handle is closed or stale");
        return -BL_SERIAL_LIVE_ERR_STATE;
    }
    *out_fd = g_slots[idx].fd;
    pthread_mutex_unlock(&g_table_mu);
    return BL_SERIAL_LIVE_OK;
}

static bool bl_sl_is_safe_name_char(unsigned char c) {
    return (c >= 'a' && c <= 'z') ||
           (c >= 'A' && c <= 'Z') ||
           (c >= '0' && c <= '9') ||
           c == '.' || c == '_' || c == '-';
}

static bool bl_sl_is_digit(unsigned char c) {
    return c >= '0' && c <= '9';
}

static bool bl_sl_has_prefix(const char *s, size_t len, const char *prefix, size_t *out_plen) {
    size_t plen = strlen(prefix);
    if (len < plen) {
        return false;
    }
    if (memcmp(s, prefix, plen) == 0) {
        *out_plen = plen;
        return true;
    }
    return false;
}

static bool bl_sl_validate_path(const uint8_t *path, size_t len, char *out_cstr, size_t out_cap) {
    if (path == NULL || len == 0u) {
        bl_sl_set_error("serial path must not be empty");
        return false;
    }
    if (len >= BL_SL_MAX_PATH_LEN || len >= out_cap) {
        bl_sl_set_error("serial path exceeds max length %u", (unsigned)(BL_SL_MAX_PATH_LEN - 1u));
        return false;
    }
    for (size_t i = 0u; i < len; i++) {
        uint8_t b = path[i];
        if (b == 0u || b == '\r' || b == '\n') {
            bl_sl_set_error("serial path contains forbidden control byte");
            return false;
        }
        if (i + 1u < len && b == '.' && path[i + 1u] == '.') {
            bl_sl_set_error("serial path contains forbidden traversal sequence");
            return false;
        }
        out_cstr[i] = (char)b;
    }
    out_cstr[len] = '\0';

    size_t plen = 0u;
    bool is_pts = false;
    if (bl_sl_has_prefix(out_cstr, len, "/dev/cu.", &plen) ||
        bl_sl_has_prefix(out_cstr, len, "/dev/tty.", &plen) ||
        bl_sl_has_prefix(out_cstr, len, "/dev/ttyUSB", &plen) ||
        bl_sl_has_prefix(out_cstr, len, "/dev/ttyACM", &plen)) {
        is_pts = false;
    } else if (bl_sl_has_prefix(out_cstr, len, "/dev/pts/", &plen)) {
        is_pts = true;
    } else {
        bl_sl_set_error("serial path prefix not allowed");
        return false;
    }

    if (len == plen) {
        bl_sl_set_error("serial path suffix must not be empty");
        return false;
    }
    for (size_t i = plen; i < len; i++) {
        unsigned char c = (unsigned char)out_cstr[i];
        if (is_pts ? !bl_sl_is_digit(c) : !bl_sl_is_safe_name_char(c)) {
            bl_sl_set_error("serial path contains disallowed character");
            return false;
        }
    }
    return true;
}

static bool bl_sl_baud_allowed(uint32_t baud) {
    switch (baud) {
        case 9600u:
        case 19200u:
        case 38400u:
        case 57600u:
        case 115200u:
        case 230400u:
        case 460800u:
        case 921600u:
            return true;
        default:
            return false;
    }
}

static bool bl_sl_baud_to_speed(uint32_t baud, speed_t *out_speed, bool *out_use_iospeed) {
    *out_use_iospeed = false;
    switch (baud) {
        case 9600u: *out_speed = B9600; return true;
        case 19200u: *out_speed = B19200; return true;
        case 38400u: *out_speed = B38400; return true;
        case 57600u: *out_speed = B57600; return true;
        case 115200u: *out_speed = B115200; return true;
        case 230400u: *out_speed = B230400; return true;
        case 460800u:
#ifdef B460800
            *out_speed = B460800;
            return true;
#else
            *out_speed = B115200;
            *out_use_iospeed = true;
            return true;
#endif
        case 921600u:
#ifdef B921600
            *out_speed = B921600;
            return true;
#else
            *out_speed = B115200;
            *out_use_iospeed = true;
            return true;
#endif
        default:
            return false;
    }
}

static int32_t bl_sl_set_nonblock_cloexec(int fd) {
    int flags = fcntl(fd, F_GETFL, 0);
    if (flags < 0) {
        bl_sl_set_error("fcntl(F_GETFL) failed: %s", strerror(errno));
        return -BL_SERIAL_LIVE_ERR_OS;
    }
    if (fcntl(fd, F_SETFL, flags | O_NONBLOCK) < 0) {
        bl_sl_set_error("fcntl(F_SETFL, O_NONBLOCK) failed: %s", strerror(errno));
        return -BL_SERIAL_LIVE_ERR_OS;
    }
    int fdflags = fcntl(fd, F_GETFD, 0);
    if (fdflags >= 0) {
        (void)fcntl(fd, F_SETFD, fdflags | FD_CLOEXEC);
    }
    return BL_SERIAL_LIVE_OK;
}

static int32_t bl_sl_configure_raw(int fd, uint32_t baud, bool is_pty) {
    struct termios tio;
    if (tcgetattr(fd, &tio) < 0) {
        bl_sl_set_error("tcgetattr failed: %s", strerror(errno));
        return -BL_SERIAL_LIVE_ERR_OS;
    }
    cfmakeraw(&tio);
    tio.c_cflag |= (CLOCAL | CREAD);
    tio.c_cflag &= (tcflag_t)~(PARENB | CSTOPB | CSIZE);
    tio.c_cflag |= CS8;
#ifdef CRTSCTS
    tio.c_cflag &= (tcflag_t)~CRTSCTS;
#endif
    tio.c_cc[VMIN] = 0;
    tio.c_cc[VTIME] = 0;

    speed_t speed = B115200;
    bool use_iospeed = false;
    if (!bl_sl_baud_to_speed(baud, &speed, &use_iospeed)) {
        bl_sl_set_error("unsupported baud rate: %u", (unsigned)baud);
        return -BL_SERIAL_LIVE_ERR_INVALID;
    }
    if (cfsetispeed(&tio, speed) < 0 || cfsetospeed(&tio, speed) < 0) {
        if (!is_pty) {
            bl_sl_set_error("cfsetispeed/cfsetospeed failed: %s", strerror(errno));
            return -BL_SERIAL_LIVE_ERR_OS;
        }
    }
    if (tcsetattr(fd, TCSANOW, &tio) < 0) {
        bl_sl_set_error("tcsetattr failed: %s", strerror(errno));
        return -BL_SERIAL_LIVE_ERR_OS;
    }
#if defined(__APPLE__)
    if (use_iospeed && !is_pty) {
        speed_t custom = (speed_t)baud;
        if (ioctl(fd, IOSSIOSPEED, &custom) < 0) {
            bl_sl_set_error("ioctl(IOSSIOSPEED, %u) failed: %s", (unsigned)baud, strerror(errno));
            return -BL_SERIAL_LIVE_ERR_UNSUPPORTED;
        }
    }
#else
    (void)use_iospeed;
#endif
    return bl_sl_set_nonblock_cloexec(fd);
}

static bool bl_sl_is_enum_entry(const char *name) {
    if (name == NULL || name[0] == '\0') {
        return false;
    }
    size_t len = strlen(name);
    size_t plen = 0u;
    if (!bl_sl_has_prefix(name, len, "cu.", &plen) &&
        !bl_sl_has_prefix(name, len, "ttyUSB", &plen) &&
        !bl_sl_has_prefix(name, len, "ttyACM", &plen)) {
        return false;
    }
    if (len == plen) {
        return false;
    }
    for (size_t i = plen; i < len; i++) {
        if (!bl_sl_is_safe_name_char((unsigned char)name[i])) {
            return false;
        }
    }
    return true;
}

static int bl_sl_cmp_cstr(const void *a, const void *b) {
    const char *sa = *(const char *const *)a;
    const char *sb = *(const char *const *)b;
    return strcmp(sa, sb);
}

static int32_t bl_sl_collect_ports(char ***out_list, uint32_t *out_count) {
    *out_list = NULL;
    *out_count = 0u;

    DIR *dir = opendir("/dev");
    if (dir == NULL) {
        bl_sl_set_error("opendir(/dev) failed: %s", strerror(errno));
        return -BL_SERIAL_LIVE_ERR_OS;
    }

    char **items = (char **)calloc(BL_SL_MAX_ENUM_PORTS, sizeof(char *));
    if (items == NULL) {
        closedir(dir);
        bl_sl_set_error("out of memory enumerating /dev");
        return -BL_SERIAL_LIVE_ERR_OS;
    }

    uint32_t count = 0u;
    struct dirent *ent = NULL;
    while ((ent = readdir(dir)) != NULL && count < BL_SL_MAX_ENUM_PORTS) {
        if (!bl_sl_is_enum_entry(ent->d_name)) {
            continue;
        }
        char full[BL_SL_MAX_PATH_LEN];
        int n = snprintf(full, sizeof(full), "/dev/%s", ent->d_name);
        if (n <= 0 || (size_t)n >= sizeof(full)) {
            continue;
        }
        char *copy = (char *)malloc((size_t)n + 1u);
        if (copy == NULL) {
            break;
        }
        memcpy(copy, full, (size_t)n + 1u);
        items[count++] = copy;
    }
    closedir(dir);

    if (count > 1u) {
        qsort(items, count, sizeof(char *), bl_sl_cmp_cstr);
    }
    *out_list = items;
    *out_count = count;
    return BL_SERIAL_LIVE_OK;
}

static void bl_sl_free_ports(char **list, uint32_t count) {
    if (list == NULL) {
        return;
    }
    for (uint32_t i = 0u; i < count; i++) {
        free(list[i]);
    }
    free(list);
}

int32_t bl_serial_live_port_count(void) {
    bl_sl_clear_error();
    char **list = NULL;
    uint32_t count = 0u;
    int32_t rc = bl_sl_collect_ports(&list, &count);
    bl_sl_free_ports(list, count);
    if (rc != BL_SERIAL_LIVE_OK) {
        return rc;
    }
    return (int32_t)count;
}

int32_t bl_serial_live_port_name(uint32_t index, uint8_t *out_name, size_t name_cap) {
    bl_sl_clear_error();
    if (out_name == NULL && name_cap > 0u) {
        bl_sl_set_error("NULL name buffer with non-zero capacity");
        return -BL_SERIAL_LIVE_ERR_INVALID;
    }
    char **list = NULL;
    uint32_t count = 0u;
    int32_t rc = bl_sl_collect_ports(&list, &count);
    if (rc != BL_SERIAL_LIVE_OK) {
        bl_sl_free_ports(list, count);
        return rc;
    }
    if (index >= count) {
        bl_sl_free_ports(list, count);
        bl_sl_set_error("serial port index %u out of range (count=%u)", (unsigned)index, (unsigned)count);
        return -BL_SERIAL_LIVE_ERR_RANGE;
    }
    size_t len = strlen(list[index]);
    if (len > name_cap || len > (size_t)INT32_MAX) {
        bl_sl_free_ports(list, count);
        bl_sl_set_error("name buffer too small (%zu < %zu)", name_cap, len);
        return -BL_SERIAL_LIVE_ERR_RANGE;
    }
    if (len > 0u) {
        memcpy(out_name, list[index], len);
    }
    bl_sl_free_ports(list, count);
    return (int32_t)len;
}

int32_t bl_serial_live_open(
    const uint8_t *path,
    size_t path_len,
    uint32_t baud,
    uint64_t *out_handle) {
    bl_sl_clear_error();
    if (out_handle == NULL) {
        bl_sl_set_error("NULL out_handle in bl_serial_live_open");
        return -BL_SERIAL_LIVE_ERR_INVALID;
    }
    *out_handle = 0u;

    char cpath[BL_SL_MAX_PATH_LEN];
    if (!bl_sl_validate_path(path, path_len, cpath, sizeof(cpath))) {
        return -BL_SERIAL_LIVE_ERR_INVALID;
    }
    if (!bl_sl_baud_allowed(baud)) {
        bl_sl_set_error("disallowed baud rate: %u", (unsigned)baud);
        return -BL_SERIAL_LIVE_ERR_INVALID;
    }

    int oflags = O_RDWR | O_NOCTTY | O_NONBLOCK;
#ifdef O_CLOEXEC
    oflags |= O_CLOEXEC;
#endif
    int fd = open(cpath, oflags);
    if (fd < 0) {
        int err = errno;
        bl_sl_set_error("open(%s) failed: %s", cpath, strerror(err));
        if (err == EACCES || err == EPERM) {
            return -BL_SERIAL_LIVE_ERR_PERMISSION;
        }
        return -BL_SERIAL_LIVE_ERR_OS;
    }

    bool is_pts = strncmp(cpath, "/dev/pts/", 9u) == 0;
    int32_t cfg_rc = bl_sl_configure_raw(fd, baud, is_pts);
    if (cfg_rc != BL_SERIAL_LIVE_OK) {
        close(fd);
        return cfg_rc;
    }

    pthread_mutex_lock(&g_table_mu);
    int32_t rc = bl_sl_slot_alloc_locked(fd, baud, is_pts, out_handle);
    pthread_mutex_unlock(&g_table_mu);
    if (rc != BL_SERIAL_LIVE_OK) {
        close(fd);
        return rc;
    }
    return BL_SERIAL_LIVE_OK;
}

int32_t bl_serial_live_pty_open(
    uint64_t *out_master_handle,
    uint64_t *out_slave_handle,
    uint8_t *out_slave_name,
    size_t name_cap) {
    bl_sl_clear_error();
    if (out_master_handle == NULL || out_slave_handle == NULL) {
        bl_sl_set_error("NULL handle pointer in bl_serial_live_pty_open");
        return -BL_SERIAL_LIVE_ERR_INVALID;
    }
    if (out_slave_name == NULL && name_cap > 0u) {
        bl_sl_set_error("NULL slave name buffer with non-zero capacity");
        return -BL_SERIAL_LIVE_ERR_INVALID;
    }
    *out_master_handle = 0u;
    *out_slave_handle = 0u;

    int master_fd = -1;
    int slave_fd = -1;
    char slave_name[BL_SL_MAX_PATH_LEN];
    memset(slave_name, 0, sizeof(slave_name));

    if (openpty(&master_fd, &slave_fd, slave_name, NULL, NULL) < 0) {
        bl_sl_set_error("openpty failed: %s", strerror(errno));
        return -BL_SERIAL_LIVE_ERR_OS;
    }

    size_t nlen = strlen(slave_name);
    if (nlen > name_cap || nlen > (size_t)INT32_MAX) {
        close(master_fd);
        close(slave_fd);
        bl_sl_set_error("slave name buffer too small (%zu < %zu)", name_cap, nlen);
        return -BL_SERIAL_LIVE_ERR_RANGE;
    }

    int32_t cfg_m = bl_sl_configure_raw(master_fd, BL_SL_DEFAULT_PTY_BAUD, true);
    if (cfg_m != BL_SERIAL_LIVE_OK) {
        close(master_fd);
        close(slave_fd);
        return cfg_m;
    }
    int32_t cfg_s = bl_sl_configure_raw(slave_fd, BL_SL_DEFAULT_PTY_BAUD, true);
    if (cfg_s != BL_SERIAL_LIVE_OK) {
        close(master_fd);
        close(slave_fd);
        return cfg_s;
    }

    pthread_mutex_lock(&g_table_mu);
    uint64_t mh = 0u;
    uint64_t sh = 0u;
    int32_t rc = bl_sl_slot_alloc_locked(master_fd, BL_SL_DEFAULT_PTY_BAUD, true, &mh);
    if (rc == BL_SERIAL_LIVE_OK) {
        rc = bl_sl_slot_alloc_locked(slave_fd, BL_SL_DEFAULT_PTY_BAUD, true, &sh);
        if (rc != BL_SERIAL_LIVE_OK) {
            uint32_t mi = 0u;
            uint32_t mg = 0u;
            if (bl_sl_parse_handle(mh, &mi, &mg)) {
                g_slots[mi].used = false;
                g_slots[mi].fd = -1;
                g_slots[mi].generation = 0u;
            }
        }
    }
    pthread_mutex_unlock(&g_table_mu);

    if (rc != BL_SERIAL_LIVE_OK) {
        close(master_fd);
        close(slave_fd);
        return rc;
    }

    *out_master_handle = mh;
    *out_slave_handle = sh;
    if (nlen > 0u) {
        memcpy(out_slave_name, slave_name, nlen);
    }
    return (int32_t)nlen;
}

int32_t bl_serial_live_write(uint64_t handle, const uint8_t *bytes, size_t len) {
    bl_sl_clear_error();
    if (bytes == NULL && len > 0u) {
        bl_sl_set_error("NULL bytes buffer with non-zero length");
        return -BL_SERIAL_LIVE_ERR_INVALID;
    }
    if (len > (size_t)INT32_MAX) {
        bl_sl_set_error("write length exceeds INT32_MAX");
        return -BL_SERIAL_LIVE_ERR_RANGE;
    }
    int fd = -1;
    int32_t rc = bl_sl_lookup_fd(handle, &fd);
    if (rc != BL_SERIAL_LIVE_OK) {
        return rc;
    }
    if (len == 0u) {
        return 0;
    }

    size_t written = 0u;
    while (written < len) {
        ssize_t n = write(fd, bytes + written, len - written);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            if (errno == EAGAIN || errno == EWOULDBLOCK) {
                if (written > 0u) {
                    return (int32_t)written;
                }
                bl_sl_set_error("serial write would block");
                return -BL_SERIAL_LIVE_ERR_TIMEOUT;
            }
            bl_sl_set_error("serial write failed: %s", strerror(errno));
            return -BL_SERIAL_LIVE_ERR_OS;
        }
        if (n == 0) {
            break;
        }
        written += (size_t)n;
    }
    return (int32_t)written;
}

static int64_t bl_sl_now_ms(void) {
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) {
        return 0;
    }
    return (int64_t)ts.tv_sec * 1000 + (int64_t)(ts.tv_nsec / 1000000L);
}

int32_t bl_serial_live_read(uint64_t handle, uint8_t *out, size_t cap, int32_t timeout_ms) {
    bl_sl_clear_error();
    if (out == NULL && cap > 0u) {
        bl_sl_set_error("NULL output buffer with non-zero capacity");
        return -BL_SERIAL_LIVE_ERR_INVALID;
    }
    if (timeout_ms < 0) {
        bl_sl_set_error("timeout_ms must be non-negative");
        return -BL_SERIAL_LIVE_ERR_INVALID;
    }
    if (cap > (size_t)INT32_MAX) {
        cap = (size_t)INT32_MAX;
    }
    int fd = -1;
    int32_t rc = bl_sl_lookup_fd(handle, &fd);
    if (rc != BL_SERIAL_LIVE_OK) {
        return rc;
    }
    if (cap == 0u) {
        return 0;
    }

    int32_t wait_ms = timeout_ms > BL_SL_MAX_TIMEOUT_MS ? BL_SL_MAX_TIMEOUT_MS : timeout_ms;
    int64_t deadline = bl_sl_now_ms() + (int64_t)wait_ms;

    for (;;) {
        int64_t now = bl_sl_now_ms();
        int64_t rem = deadline - now;
        int poll_ms = rem <= 0 ? 0 : (rem > INT_MAX ? INT_MAX : (int)rem);

        struct pollfd pfd;
        pfd.fd = fd;
        pfd.events = POLLIN;
        pfd.revents = 0;

        int pr = poll(&pfd, 1u, poll_ms);
        if (pr < 0) {
            if (errno == EINTR) {
                continue;
            }
            bl_sl_set_error("poll failed: %s", strerror(errno));
            return -BL_SERIAL_LIVE_ERR_OS;
        }
        if (pr == 0) {
            bl_sl_set_error("serial read timed out after %d ms", wait_ms);
            return -BL_SERIAL_LIVE_ERR_TIMEOUT;
        }
        if ((pfd.revents & (POLLERR | POLLNVAL)) != 0 && (pfd.revents & POLLIN) == 0) {
            bl_sl_set_error("serial poll error revents=0x%x", (unsigned)pfd.revents);
            return -BL_SERIAL_LIVE_ERR_OS;
        }

        ssize_t n = read(fd, out, cap);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            if (errno == EAGAIN || errno == EWOULDBLOCK) {
                if (deadline - bl_sl_now_ms() <= 0) {
                    bl_sl_set_error("serial read timed out after %d ms", wait_ms);
                    return -BL_SERIAL_LIVE_ERR_TIMEOUT;
                }
                continue;
            }
            bl_sl_set_error("serial read failed: %s", strerror(errno));
            return -BL_SERIAL_LIVE_ERR_OS;
        }
        return (int32_t)n;
    }
}

int32_t bl_serial_live_close(uint64_t handle) {
    bl_sl_clear_error();
    uint32_t idx = 0u;
    uint32_t gen = 0u;
    if (!bl_sl_parse_handle(handle, &idx, &gen)) {
        bl_sl_set_error("invalid serial handle");
        return -BL_SERIAL_LIVE_ERR_STATE;
    }

    int fd = -1;
    pthread_mutex_lock(&g_table_mu);
    if (!g_slots[idx].used || g_slots[idx].generation != gen) {
        pthread_mutex_unlock(&g_table_mu);
        bl_sl_set_error("serial handle already closed or stale");
        return -BL_SERIAL_LIVE_ERR_STATE;
    }
    fd = g_slots[idx].fd;
    g_slots[idx].used = false;
    g_slots[idx].fd = -1;
    g_slots[idx].generation = 0u;
    g_slots[idx].baud = 0u;
    g_slots[idx].is_pty = false;
    pthread_mutex_unlock(&g_table_mu);

    if (fd >= 0 && close(fd) < 0) {
        bl_sl_set_error("close failed: %s", strerror(errno));
        return -BL_SERIAL_LIVE_ERR_OS;
    }
    return BL_SERIAL_LIVE_OK;
}
