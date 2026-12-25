// SPDX-License-Identifier: MIT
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

#include "term_tty_shim.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/resource.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>

#if defined(__APPLE__)
#include <util.h>
#elif defined(__linux__)
#include <pty.h>
#endif

#define BS_TTY_MAX_HANDLES 64u
#define BS_TTY_MAX_COLS 2048u
#define BS_TTY_MAX_ROWS 1024u
#define BS_TTY_MAX_TIMEOUT_MS 60000
#define BS_TTY_ERR_BUF_SIZE 512u

typedef struct {
    bool used;
    int fd;
    uint32_t generation;
} bs_tty_slot_t;

static pthread_mutex_t g_tty_mu = PTHREAD_MUTEX_INITIALIZER;
static bs_tty_slot_t g_tty_slots[BS_TTY_MAX_HANDLES];
static uint32_t g_tty_next_gen = 1u;

static _Thread_local char g_tty_err[BS_TTY_ERR_BUF_SIZE];
static _Thread_local size_t g_tty_err_len = 0u;

static void bs_tty_clear_err(void) {
    g_tty_err[0] = '\0';
    g_tty_err_len = 0u;
}

static void bs_tty_set_err(const char *fmt, ...) {
    va_list args;
    va_start(args, fmt);
    int n = vsnprintf(g_tty_err, sizeof(g_tty_err), fmt, args);
    va_end(args);
    if (n <= 0) {
        g_tty_err[0] = '\0';
        g_tty_err_len = 0u;
    } else if ((size_t)n >= sizeof(g_tty_err)) {
        g_tty_err_len = sizeof(g_tty_err) - 1u;
    } else {
        g_tty_err_len = (size_t)n;
    }
}

uint64_t bs_term_tty_live_last_error(uint8_t *buf, size_t len) {
    if (buf != NULL && len > 0u && g_tty_err_len > 0u) {
        size_t n = g_tty_err_len < len ? g_tty_err_len : len;
        memcpy(buf, g_tty_err, n);
    }
    return (uint64_t)g_tty_err_len;
}

static uint64_t bs_tty_make_handle(uint32_t idx, uint32_t gen) {
    return ((uint64_t)gen << 32) | (uint64_t)(idx + 1u);
}

static bool bs_tty_parse_handle(uint64_t handle, uint32_t *out_idx, uint32_t *out_gen) {
    uint32_t low = (uint32_t)(handle & 0xFFFFFFFFu);
    uint32_t gen = (uint32_t)(handle >> 32);
    if (gen == 0u || low == 0u || low > BS_TTY_MAX_HANDLES) {
        return false;
    }
    *out_idx = low - 1u;
    *out_gen = gen;
    return true;
}

static int32_t bs_tty_alloc_slot_locked(int fd, uint64_t *out_handle) {
    for (uint32_t i = 0u; i < BS_TTY_MAX_HANDLES; i++) {
        if (!g_tty_slots[i].used) {
            uint32_t gen = g_tty_next_gen++;
            if (g_tty_next_gen == 0u) {
                g_tty_next_gen = 1u;
            }
            g_tty_slots[i].used = true;
            g_tty_slots[i].fd = fd;
            g_tty_slots[i].generation = gen;
            *out_handle = bs_tty_make_handle(i, gen);
            return BS_TTY_LIVE_OK;
        }
    }
    bs_tty_set_err("pty handle table exhausted (max %u)", (unsigned)BS_TTY_MAX_HANDLES);
    return -BS_TTY_LIVE_ERR_NO_SLOTS;
}

static int32_t bs_tty_lookup_fd(uint64_t handle, int *out_fd) {
    uint32_t idx = 0u;
    uint32_t gen = 0u;
    if (!bs_tty_parse_handle(handle, &idx, &gen)) {
        bs_tty_set_err("invalid pty handle");
        return -BS_TTY_LIVE_ERR_STATE;
    }
    pthread_mutex_lock(&g_tty_mu);
    if (!g_tty_slots[idx].used || g_tty_slots[idx].generation != gen || g_tty_slots[idx].fd < 0) {
        pthread_mutex_unlock(&g_tty_mu);
        bs_tty_set_err("pty handle is closed or stale");
        return -BS_TTY_LIVE_ERR_STATE;
    }
    *out_fd = g_tty_slots[idx].fd;
    pthread_mutex_unlock(&g_tty_mu);
    return BS_TTY_LIVE_OK;
}

static int64_t bs_tty_now_ms(void) {
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) {
        return 0;
    }
    return (int64_t)ts.tv_sec * 1000 + (int64_t)(ts.tv_nsec / 1000000L);
}

static int32_t bs_tty_configure_raw_nonblock(int fd) {
    struct termios tio;
    if (tcgetattr(fd, &tio) < 0) {
        bs_tty_set_err("tcgetattr failed: %s", strerror(errno));
        return -BS_TTY_LIVE_ERR_OS;
    }
    cfmakeraw(&tio);
    tio.c_cc[VMIN] = 0;
    tio.c_cc[VTIME] = 0;
    if (tcsetattr(fd, TCSANOW, &tio) < 0) {
        bs_tty_set_err("tcsetattr failed: %s", strerror(errno));
        return -BS_TTY_LIVE_ERR_OS;
    }
    int flags = fcntl(fd, F_GETFL, 0);
    if (flags < 0) {
        bs_tty_set_err("fcntl(F_GETFL) failed: %s", strerror(errno));
        return -BS_TTY_LIVE_ERR_OS;
    }
    if (fcntl(fd, F_SETFL, flags | O_NONBLOCK) < 0) {
        bs_tty_set_err("fcntl(F_SETFL, O_NONBLOCK) failed: %s", strerror(errno));
        return -BS_TTY_LIVE_ERR_OS;
    }
    int fdflags = fcntl(fd, F_GETFD, 0);
    if (fdflags >= 0) {
        (void)fcntl(fd, F_SETFD, fdflags | FD_CLOEXEC);
    }
    return BS_TTY_LIVE_OK;
}

int32_t bs_term_tty_live_isatty(int32_t fd) {
    bs_tty_clear_err();
    if (fd < 0) {
        bs_tty_set_err("negative file descriptor");
        return -BS_TTY_LIVE_ERR_INVALID;
    }
    return isatty((int)fd) ? 1 : 0;
}

int32_t bs_term_tty_live_fd_winsize(
    int32_t fd,
    uint32_t *out_cols,
    uint32_t *out_rows,
    uint32_t *out_xpix,
    uint32_t *out_ypix) {
    bs_tty_clear_err();
    if (fd < 0 || out_cols == NULL || out_rows == NULL || out_xpix == NULL || out_ypix == NULL) {
        bs_tty_set_err("invalid fd or NULL output pointer");
        return -BS_TTY_LIVE_ERR_INVALID;
    }
    struct winsize ws;
    memset(&ws, 0, sizeof(ws));
    if (ioctl((int)fd, TIOCGWINSZ, &ws) != 0) {
        bs_tty_set_err("ioctl(TIOCGWINSZ) failed: %s", strerror(errno));
        return -BS_TTY_LIVE_ERR_OS;
    }
    *out_cols = (uint32_t)ws.ws_col;
    *out_rows = (uint32_t)ws.ws_row;
    *out_xpix = (uint32_t)ws.ws_xpixel;
    *out_ypix = (uint32_t)ws.ws_ypixel;
    return BS_TTY_LIVE_OK;
}

int32_t bs_term_tty_live_peak_rss_bytes(uint64_t *out_bytes) {
    bs_tty_clear_err();
    if (out_bytes == NULL) {
        bs_tty_set_err("NULL out_bytes pointer");
        return -BS_TTY_LIVE_ERR_INVALID;
    }
    struct rusage ru;
    memset(&ru, 0, sizeof(ru));
    if (getrusage(RUSAGE_SELF, &ru) != 0) {
        bs_tty_set_err("getrusage(RUSAGE_SELF) failed: %s", strerror(errno));
        return -BS_TTY_LIVE_ERR_OS;
    }
    if (ru.ru_maxrss < 0) {
        bs_tty_set_err("getrusage returned negative ru_maxrss");
        return -BS_TTY_LIVE_ERR_OS;
    }
    uint64_t raw = (uint64_t)ru.ru_maxrss;
#if defined(__APPLE__)
    *out_bytes = raw;
    return BS_TTY_LIVE_OK;
#elif defined(__linux__)
    if (raw > UINT64_MAX / 1024u) {
        bs_tty_set_err("ru_maxrss KiB->bytes overflow");
        return -BS_TTY_LIVE_ERR_RANGE;
    }
    *out_bytes = raw * 1024u;
    return BS_TTY_LIVE_OK;
#else
    *out_bytes = raw * 1024u;
    return BS_TTY_LIVE_OK;
#endif
}

int32_t bs_term_tty_live_pty_open(
    uint32_t cols,
    uint32_t rows,
    uint64_t *out_master_handle,
    uint64_t *out_slave_handle) {
    bs_tty_clear_err();
    if (out_master_handle == NULL || out_slave_handle == NULL) {
        bs_tty_set_err("NULL handle pointer in pty_open");
        return -BS_TTY_LIVE_ERR_INVALID;
    }
    *out_master_handle = 0u;
    *out_slave_handle = 0u;
    if (cols == 0u || rows == 0u || cols > BS_TTY_MAX_COLS || rows > BS_TTY_MAX_ROWS) {
        bs_tty_set_err("invalid pty dimensions %ux%u", (unsigned)cols, (unsigned)rows);
        return -BS_TTY_LIVE_ERR_INVALID;
    }

    struct winsize ws;
    memset(&ws, 0, sizeof(ws));
    ws.ws_col = (unsigned short)cols;
    ws.ws_row = (unsigned short)rows;
    ws.ws_xpixel = (unsigned short)(cols * 8u > 65535u ? 65535u : cols * 8u);
    ws.ws_ypixel = (unsigned short)(rows * 16u > 65535u ? 65535u : rows * 16u);

    int master_fd = -1;
    int slave_fd = -1;
    if (openpty(&master_fd, &slave_fd, NULL, NULL, &ws) < 0) {
        bs_tty_set_err("openpty failed: %s", strerror(errno));
        return -BS_TTY_LIVE_ERR_OS;
    }

    (void)ioctl(slave_fd, TIOCSWINSZ, &ws);
    int32_t cfg_m = bs_tty_configure_raw_nonblock(master_fd);
    if (cfg_m != BS_TTY_LIVE_OK) {
        close(master_fd);
        close(slave_fd);
        return cfg_m;
    }
    int32_t cfg_s = bs_tty_configure_raw_nonblock(slave_fd);
    if (cfg_s != BS_TTY_LIVE_OK) {
        close(master_fd);
        close(slave_fd);
        return cfg_s;
    }

    pthread_mutex_lock(&g_tty_mu);
    uint64_t mh = 0u;
    uint64_t sh = 0u;
    int32_t rc = bs_tty_alloc_slot_locked(master_fd, &mh);
    if (rc == BS_TTY_LIVE_OK) {
        rc = bs_tty_alloc_slot_locked(slave_fd, &sh);
        if (rc != BS_TTY_LIVE_OK) {
            uint32_t mi = 0u;
            uint32_t mg = 0u;
            if (bs_tty_parse_handle(mh, &mi, &mg)) {
                g_tty_slots[mi].used = false;
                g_tty_slots[mi].fd = -1;
                g_tty_slots[mi].generation = 0u;
            }
        }
    }
    pthread_mutex_unlock(&g_tty_mu);

    if (rc != BS_TTY_LIVE_OK) {
        close(master_fd);
        close(slave_fd);
        return rc;
    }
    *out_master_handle = mh;
    *out_slave_handle = sh;
    return BS_TTY_LIVE_OK;
}

int32_t bs_term_tty_live_pty_isatty(uint64_t handle) {
    bs_tty_clear_err();
    int fd = -1;
    int32_t rc = bs_tty_lookup_fd(handle, &fd);
    if (rc != BS_TTY_LIVE_OK) {
        return rc;
    }
    return isatty(fd) ? 1 : 0;
}

int32_t bs_term_tty_live_pty_winsize(
    uint64_t handle,
    uint32_t *out_cols,
    uint32_t *out_rows,
    uint32_t *out_xpix,
    uint32_t *out_ypix) {
    bs_tty_clear_err();
    if (out_cols == NULL || out_rows == NULL || out_xpix == NULL || out_ypix == NULL) {
        bs_tty_set_err("NULL winsize output pointer");
        return -BS_TTY_LIVE_ERR_INVALID;
    }
    int fd = -1;
    int32_t rc = bs_tty_lookup_fd(handle, &fd);
    if (rc != BS_TTY_LIVE_OK) {
        return rc;
    }
    struct winsize ws;
    memset(&ws, 0, sizeof(ws));
    if (ioctl(fd, TIOCGWINSZ, &ws) != 0) {
        bs_tty_set_err("ioctl(TIOCGWINSZ) on pty failed: %s", strerror(errno));
        return -BS_TTY_LIVE_ERR_OS;
    }
    *out_cols = (uint32_t)ws.ws_col;
    *out_rows = (uint32_t)ws.ws_row;
    *out_xpix = (uint32_t)ws.ws_xpixel;
    *out_ypix = (uint32_t)ws.ws_ypixel;
    return BS_TTY_LIVE_OK;
}

int32_t bs_term_tty_live_pty_set_winsize(uint64_t handle, uint32_t cols, uint32_t rows) {
    bs_tty_clear_err();
    if (cols == 0u || rows == 0u || cols > BS_TTY_MAX_COLS || rows > BS_TTY_MAX_ROWS) {
        bs_tty_set_err("invalid winsize %ux%u", (unsigned)cols, (unsigned)rows);
        return -BS_TTY_LIVE_ERR_INVALID;
    }
    int fd = -1;
    int32_t rc = bs_tty_lookup_fd(handle, &fd);
    if (rc != BS_TTY_LIVE_OK) {
        return rc;
    }
    struct winsize ws;
    memset(&ws, 0, sizeof(ws));
    ws.ws_col = (unsigned short)cols;
    ws.ws_row = (unsigned short)rows;
    ws.ws_xpixel = (unsigned short)(cols * 8u > 65535u ? 65535u : cols * 8u);
    ws.ws_ypixel = (unsigned short)(rows * 16u > 65535u ? 65535u : rows * 16u);
    if (ioctl(fd, TIOCSWINSZ, &ws) != 0) {
        bs_tty_set_err("ioctl(TIOCSWINSZ) failed: %s", strerror(errno));
        return -BS_TTY_LIVE_ERR_OS;
    }
    return BS_TTY_LIVE_OK;
}

int32_t bs_term_tty_live_pty_write(uint64_t handle, const uint8_t *bytes, size_t len) {
    bs_tty_clear_err();
    if (bytes == NULL && len > 0u) {
        bs_tty_set_err("NULL bytes buffer with non-zero length");
        return -BS_TTY_LIVE_ERR_INVALID;
    }
    if (len > (size_t)INT32_MAX) {
        bs_tty_set_err("write length exceeds INT32_MAX");
        return -BS_TTY_LIVE_ERR_RANGE;
    }
    int fd = -1;
    int32_t rc = bs_tty_lookup_fd(handle, &fd);
    if (rc != BS_TTY_LIVE_OK) {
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
                bs_tty_set_err("pty write would block");
                return -BS_TTY_LIVE_ERR_TIMEOUT;
            }
            bs_tty_set_err("pty write failed: %s", strerror(errno));
            return -BS_TTY_LIVE_ERR_OS;
        }
        if (n == 0) {
            break;
        }
        written += (size_t)n;
    }
    return (int32_t)written;
}

int32_t bs_term_tty_live_pty_read(uint64_t handle, uint8_t *out, size_t cap, int32_t timeout_ms) {
    bs_tty_clear_err();
    if (out == NULL && cap > 0u) {
        bs_tty_set_err("NULL read buffer with non-zero capacity");
        return -BS_TTY_LIVE_ERR_INVALID;
    }
    if (timeout_ms < 0) {
        bs_tty_set_err("timeout_ms must be non-negative");
        return -BS_TTY_LIVE_ERR_INVALID;
    }
    if (cap > (size_t)INT32_MAX) {
        cap = (size_t)INT32_MAX;
    }
    int fd = -1;
    int32_t rc = bs_tty_lookup_fd(handle, &fd);
    if (rc != BS_TTY_LIVE_OK) {
        return rc;
    }
    if (cap == 0u) {
        return 0;
    }

    int32_t wait_ms = timeout_ms > BS_TTY_MAX_TIMEOUT_MS ? BS_TTY_MAX_TIMEOUT_MS : timeout_ms;
    int64_t deadline = bs_tty_now_ms() + (int64_t)wait_ms;

    for (;;) {
        int64_t rem = deadline - bs_tty_now_ms();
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
            bs_tty_set_err("poll failed: %s", strerror(errno));
            return -BS_TTY_LIVE_ERR_OS;
        }
        if (pr == 0) {
            bs_tty_set_err("pty read timed out after %d ms", wait_ms);
            return -BS_TTY_LIVE_ERR_TIMEOUT;
        }
        if ((pfd.revents & (POLLERR | POLLNVAL)) != 0 && (pfd.revents & POLLIN) == 0) {
            bs_tty_set_err("pty poll error revents=0x%x", (unsigned)pfd.revents);
            return -BS_TTY_LIVE_ERR_OS;
        }
        ssize_t n = read(fd, out, cap);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            if (errno == EAGAIN || errno == EWOULDBLOCK) {
                if (deadline - bs_tty_now_ms() <= 0) {
                    bs_tty_set_err("pty read timed out after %d ms", wait_ms);
                    return -BS_TTY_LIVE_ERR_TIMEOUT;
                }
                continue;
            }
            bs_tty_set_err("pty read failed: %s", strerror(errno));
            return -BS_TTY_LIVE_ERR_OS;
        }
        return (int32_t)n;
    }
}

int32_t bs_term_tty_live_pty_exchange(
    uint64_t writer_handle,
    uint64_t reader_handle,
    const uint8_t *tx,
    size_t tx_len,
    uint8_t *rx,
    size_t rx_cap,
    int32_t timeout_ms) {
    bs_tty_clear_err();
    if ((tx == NULL && tx_len > 0u) || (rx == NULL && tx_len > 0u)) {
        bs_tty_set_err("NULL buffer in pty_exchange");
        return -BS_TTY_LIVE_ERR_INVALID;
    }
    if (timeout_ms < 0) {
        bs_tty_set_err("timeout_ms must be non-negative");
        return -BS_TTY_LIVE_ERR_INVALID;
    }
    if (tx_len > rx_cap || tx_len > (size_t)INT32_MAX) {
        bs_tty_set_err("rx buffer too small for tx_len (%zu > %zu)", tx_len, rx_cap);
        return -BS_TTY_LIVE_ERR_RANGE;
    }
    int wfd = -1;
    int rfd = -1;
    int32_t rc = bs_tty_lookup_fd(writer_handle, &wfd);
    if (rc != BS_TTY_LIVE_OK) {
        return rc;
    }
    rc = bs_tty_lookup_fd(reader_handle, &rfd);
    if (rc != BS_TTY_LIVE_OK) {
        return rc;
    }
    if (tx_len == 0u) {
        return 0;
    }

    int32_t wait_ms = timeout_ms > BS_TTY_MAX_TIMEOUT_MS ? BS_TTY_MAX_TIMEOUT_MS : timeout_ms;
    int64_t deadline = bs_tty_now_ms() + (int64_t)wait_ms;
    size_t sent = 0u;
    size_t recvd = 0u;

    while (recvd < tx_len) {
        bool progressed = false;

        if (sent < tx_len) {
            ssize_t wn = write(wfd, tx + sent, tx_len - sent);
            if (wn > 0) {
                sent += (size_t)wn;
                progressed = true;
            } else if (wn < 0 && errno != EINTR && errno != EAGAIN && errno != EWOULDBLOCK) {
                bs_tty_set_err("pty_exchange write failed: %s", strerror(errno));
                return -BS_TTY_LIVE_ERR_OS;
            }
        }

        if (recvd < tx_len) {
            ssize_t rn = read(rfd, rx + recvd, tx_len - recvd);
            if (rn > 0) {
                recvd += (size_t)rn;
                progressed = true;
            } else if (rn < 0 && errno != EINTR && errno != EAGAIN && errno != EWOULDBLOCK) {
                bs_tty_set_err("pty_exchange read failed: %s", strerror(errno));
                return -BS_TTY_LIVE_ERR_OS;
            }
        }

        if (recvd >= tx_len) {
            break;
        }
        if (progressed) {
            continue;
        }

        int64_t rem = deadline - bs_tty_now_ms();
        if (rem <= 0) {
            bs_tty_set_err("pty_exchange timed out (sent=%zu recvd=%zu of %zu)", sent, recvd, tx_len);
            return -BS_TTY_LIVE_ERR_TIMEOUT;
        }
        int poll_ms = rem > INT_MAX ? INT_MAX : (int)rem;
        struct pollfd pfds[2];
        nfds_t nfds = 0u;
        pfds[nfds].fd = rfd;
        pfds[nfds].events = POLLIN;
        pfds[nfds].revents = 0;
        nfds += 1u;
        if (sent < tx_len) {
            pfds[nfds].fd = wfd;
            pfds[nfds].events = POLLOUT;
            pfds[nfds].revents = 0;
            nfds += 1u;
        }
        int pr = poll(pfds, nfds, poll_ms);
        if (pr < 0) {
            if (errno == EINTR) {
                continue;
            }
            bs_tty_set_err("pty_exchange poll failed: %s", strerror(errno));
            return -BS_TTY_LIVE_ERR_OS;
        }
        if (pr == 0) {
            bs_tty_set_err("pty_exchange poll timed out (sent=%zu recvd=%zu of %zu)", sent, recvd, tx_len);
            return -BS_TTY_LIVE_ERR_TIMEOUT;
        }
    }
    return (int32_t)recvd;
}

int32_t bs_term_tty_live_pty_close(uint64_t handle) {
    bs_tty_clear_err();
    uint32_t idx = 0u;
    uint32_t gen = 0u;
    if (!bs_tty_parse_handle(handle, &idx, &gen)) {
        bs_tty_set_err("invalid pty handle");
        return -BS_TTY_LIVE_ERR_STATE;
    }

    int fd = -1;
    pthread_mutex_lock(&g_tty_mu);
    if (!g_tty_slots[idx].used || g_tty_slots[idx].generation != gen) {
        pthread_mutex_unlock(&g_tty_mu);
        bs_tty_set_err("pty handle already closed or stale");
        return -BS_TTY_LIVE_ERR_STATE;
    }
    fd = g_tty_slots[idx].fd;
    g_tty_slots[idx].used = false;
    g_tty_slots[idx].fd = -1;
    g_tty_slots[idx].generation = 0u;
    pthread_mutex_unlock(&g_tty_mu);

    if (fd >= 0 && close(fd) < 0) {
        bs_tty_set_err("close failed: %s", strerror(errno));
        return -BS_TTY_LIVE_ERR_OS;
    }
    return BS_TTY_LIVE_OK;
}
