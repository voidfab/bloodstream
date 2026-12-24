#if defined(__APPLE__)
#define _DARWIN_C_SOURCE 1
#elif defined(__linux__)
#define _GNU_SOURCE 1
#endif

#include "sysinfo_live_shim.h"

#include <errno.h>
#include <ifaddrs.h>
#include <limits.h>
#include <net/if.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/statvfs.h>
#include <unistd.h>

#if defined(__APPLE__)
#include <mach/mach.h>
#include <mach/mach_host.h>
#include <sys/sysctl.h>
#elif defined(__linux__)
#include <linux/if_link.h>
#endif

#define BL_SI_ERR_BUF_SIZE 512u
#define BL_SI_MAX_PATH_LEN 1024u
#define BL_SI_MAX_NETIFS 1024u

static _Thread_local char g_last_error[BL_SI_ERR_BUF_SIZE];
static _Thread_local size_t g_last_error_len = 0u;

static void bl_si_clear_error(void) {
    g_last_error[0] = '\0';
    g_last_error_len = 0u;
}

static void bl_si_set_error(const char *fmt, ...) {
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

static bool bl_si_mul_u64(uint64_t a, uint64_t b, uint64_t *out) {
    if (a != 0u && b > UINT64_MAX / a) {
        return false;
    }
    *out = a * b;
    return true;
}

static bool bl_si_add_u64(uint64_t a, uint64_t b, uint64_t *out) {
    if (a > UINT64_MAX - b) {
        return false;
    }
    *out = a + b;
    return true;
}

static int32_t bl_si_copy_path(const uint8_t *path, size_t path_len, char *dst, size_t dst_cap) {
    if (path == NULL || path_len == 0u) {
        bl_si_set_error("disk path must not be empty");
        return BL_SYSINFO_LIVE_ERR_INVALID;
    }
    if (path_len > BL_SI_MAX_PATH_LEN || path_len >= dst_cap) {
        bl_si_set_error("disk path exceeds maximum length (%u)", (unsigned)BL_SI_MAX_PATH_LEN);
        return BL_SYSINFO_LIVE_ERR_RANGE;
    }
    for (size_t i = 0u; i < path_len; ++i) {
        if (path[i] == 0u) {
            bl_si_set_error("disk path must not contain NUL bytes");
            return BL_SYSINFO_LIVE_ERR_INVALID;
        }
    }
    memcpy(dst, path, path_len);
    dst[path_len] = '\0';
    return BL_SYSINFO_LIVE_OK;
}

uint64_t bl_sysinfo_live_last_error(uint8_t *buf, size_t len) {
    if (buf != NULL && len > 0u && g_last_error_len > 0u) {
        size_t n = g_last_error_len < len ? g_last_error_len : len;
        memcpy(buf, g_last_error, n);
    }
    return (uint64_t)g_last_error_len;
}

int32_t bl_sysinfo_live_cpu_count(void) {
    bl_si_clear_error();
#if defined(__APPLE__)
    int32_t count = 0;
    size_t sz = sizeof(count);
    if (sysctlbyname("hw.logicalcpu", &count, &sz, NULL, 0u) == 0 && count > 0) {
        return count;
    }
    long n = sysconf(_SC_NPROCESSORS_ONLN);
    if (n <= 0 || n > INT32_MAX) {
        bl_si_set_error("failed to query logical CPU count");
        return -BL_SYSINFO_LIVE_ERR_OS;
    }
    return (int32_t)n;
#elif defined(__linux__)
    long n = sysconf(_SC_NPROCESSORS_ONLN);
    if (n <= 0 || n > INT32_MAX) {
        bl_si_set_error("failed to query online CPU count");
        return -BL_SYSINFO_LIVE_ERR_OS;
    }
    return (int32_t)n;
#else
    bl_si_set_error("cpu_count unsupported on this platform");
    return -BL_SYSINFO_LIVE_ERR_UNSUPPORTED;
#endif
}

int32_t bl_sysinfo_live_loadavg(double *out_1m, double *out_5m, double *out_15m) {
    bl_si_clear_error();
    if (out_1m == NULL || out_5m == NULL || out_15m == NULL) {
        bl_si_set_error("loadavg output pointer is NULL");
        return BL_SYSINFO_LIVE_ERR_INVALID;
    }
#if defined(__APPLE__) || defined(__linux__)
    double loads[3] = {0.0, 0.0, 0.0};
    int got = getloadavg(loads, 3);
    if (got != 3) {
        bl_si_set_error("getloadavg failed: %s", strerror(errno));
        return BL_SYSINFO_LIVE_ERR_OS;
    }
    *out_1m = loads[0];
    *out_5m = loads[1];
    *out_15m = loads[2];
    return BL_SYSINFO_LIVE_OK;
#else
    bl_si_set_error("loadavg unsupported on this platform");
    return BL_SYSINFO_LIVE_ERR_UNSUPPORTED;
#endif
}

int32_t bl_sysinfo_live_memory(
    uint64_t *out_total_bytes,
    uint64_t *out_used_bytes,
    uint64_t *out_free_bytes) {
    bl_si_clear_error();
    if (out_total_bytes == NULL || out_used_bytes == NULL || out_free_bytes == NULL) {
        bl_si_set_error("memory output pointer is NULL");
        return BL_SYSINFO_LIVE_ERR_INVALID;
    }
#if defined(__APPLE__)
    uint64_t total = 0u;
    size_t sz = sizeof(total);
    if (sysctlbyname("hw.memsize", &total, &sz, NULL, 0u) != 0 || total == 0u) {
        bl_si_set_error("sysctlbyname(hw.memsize) failed: %s", strerror(errno));
        return BL_SYSINFO_LIVE_ERR_OS;
    }
    mach_port_t host = mach_host_self();
    vm_size_t page_size = 0u;
    kern_return_t kr = host_page_size(host, &page_size);
    if (kr != KERN_SUCCESS || page_size == 0u) {
        mach_port_deallocate(mach_task_self(), host);
        bl_si_set_error("host_page_size failed: %d", (int)kr);
        return BL_SYSINFO_LIVE_ERR_OS;
    }
    vm_statistics64_data_t vm;
    memset(&vm, 0, sizeof(vm));
    mach_msg_type_number_t count = HOST_VM_INFO64_COUNT;
    kr = host_statistics64(host, HOST_VM_INFO64, (host_info64_t)&vm, &count);
    mach_port_deallocate(mach_task_self(), host);
    if (kr != KERN_SUCCESS) {
        bl_si_set_error("host_statistics64 failed: %d", (int)kr);
        return BL_SYSINFO_LIVE_ERR_OS;
    }
    uint64_t used_pages = 0u;
    uint64_t used_bytes = 0u;
    if (!bl_si_add_u64((uint64_t)vm.active_count, (uint64_t)vm.wire_count, &used_pages) ||
        !bl_si_add_u64(used_pages, (uint64_t)vm.compressor_page_count, &used_pages) ||
        !bl_si_mul_u64(used_pages, (uint64_t)page_size, &used_bytes)) {
        bl_si_set_error("memory calculation overflow");
        return BL_SYSINFO_LIVE_ERR_OVERFLOW;
    }
    if (used_bytes > total) {
        used_bytes = total;
    }
    uint64_t free_bytes = total - used_bytes;
    *out_total_bytes = total;
    *out_used_bytes = used_bytes;
    *out_free_bytes = free_bytes;
    return BL_SYSINFO_LIVE_OK;
#elif defined(__linux__)
    FILE *fp = fopen("/proc/meminfo", "r");
    if (fp == NULL) {
        bl_si_set_error("fopen(/proc/meminfo) failed: %s", strerror(errno));
        return BL_SYSINFO_LIVE_ERR_OS;
    }
    char line[256];
    uint64_t total_kb = 0u;
    uint64_t avail_kb = 0u;
    uint64_t free_kb = 0u;
    bool has_total = false;
    bool has_avail = false;
    bool has_free = false;
    while (fgets(line, sizeof(line), fp) != NULL) {
        unsigned long long val = 0ull;
        if (!has_total && sscanf(line, "MemTotal: %llu kB", &val) == 1) {
            total_kb = (uint64_t)val;
            has_total = true;
        } else if (!has_avail && sscanf(line, "MemAvailable: %llu kB", &val) == 1) {
            avail_kb = (uint64_t)val;
            has_avail = true;
        } else if (!has_free && sscanf(line, "MemFree: %llu kB", &val) == 1) {
            free_kb = (uint64_t)val;
            has_free = true;
        }
    }
    fclose(fp);
    if (!has_total || (!has_avail && !has_free)) {
        bl_si_set_error("incomplete /proc/meminfo data");
        return BL_SYSINFO_LIVE_ERR_OS;
    }
    uint64_t total = 0u;
    uint64_t free_bytes = 0u;
    uint64_t avail_src = has_avail ? avail_kb : free_kb;
    if (!bl_si_mul_u64(total_kb, 1024u, &total) ||
        !bl_si_mul_u64(avail_src, 1024u, &free_bytes)) {
        bl_si_set_error("memory calculation overflow");
        return BL_SYSINFO_LIVE_ERR_OVERFLOW;
    }
    if (free_bytes > total) {
        free_bytes = total;
    }
    *out_total_bytes = total;
    *out_free_bytes = free_bytes;
    *out_used_bytes = total - free_bytes;
    return BL_SYSINFO_LIVE_OK;
#else
    bl_si_set_error("memory unsupported on this platform");
    return BL_SYSINFO_LIVE_ERR_UNSUPPORTED;
#endif
}

int32_t bl_sysinfo_live_disk(
    const uint8_t *path,
    size_t path_len,
    uint64_t *out_total_bytes,
    uint64_t *out_avail_bytes) {
    bl_si_clear_error();
    if (out_total_bytes == NULL || out_avail_bytes == NULL) {
        bl_si_set_error("disk output pointer is NULL");
        return BL_SYSINFO_LIVE_ERR_INVALID;
    }
    char cpath[BL_SI_MAX_PATH_LEN + 1u];
    int32_t rc = bl_si_copy_path(path, path_len, cpath, sizeof(cpath));
    if (rc != BL_SYSINFO_LIVE_OK) {
        return rc;
    }
#if defined(__APPLE__) || defined(__linux__)
    struct statvfs st;
    memset(&st, 0, sizeof(st));
    if (statvfs(cpath, &st) != 0) {
        bl_si_set_error("statvfs failed: %s", strerror(errno));
        return BL_SYSINFO_LIVE_ERR_OS;
    }
    uint64_t unit = (st.f_frsize > 0u) ? (uint64_t)st.f_frsize : (uint64_t)st.f_bsize;
    uint64_t total = 0u;
    uint64_t avail = 0u;
    if (!bl_si_mul_u64((uint64_t)st.f_blocks, unit, &total) ||
        !bl_si_mul_u64((uint64_t)st.f_bavail, unit, &avail)) {
        bl_si_set_error("statvfs size calculation overflow");
        return BL_SYSINFO_LIVE_ERR_OVERFLOW;
    }
    if (avail > total) {
        avail = total;
    }
    *out_total_bytes = total;
    *out_avail_bytes = avail;
    return BL_SYSINFO_LIVE_OK;
#else
    bl_si_set_error("disk unsupported on this platform");
    return BL_SYSINFO_LIVE_ERR_UNSUPPORTED;
#endif
}

static bool bl_si_is_link_if(const struct ifaddrs *ifa) {
    if (ifa == NULL || ifa->ifa_name == NULL || ifa->ifa_addr == NULL) {
        return false;
    }
#if defined(__APPLE__)
    return ifa->ifa_addr->sa_family == AF_LINK;
#elif defined(__linux__)
    return ifa->ifa_addr->sa_family == AF_PACKET;
#else
    return false;
#endif
}

int32_t bl_sysinfo_live_netif_count(void) {
    bl_si_clear_error();
#if defined(__APPLE__) || defined(__linux__)
    struct ifaddrs *ifap = NULL;
    if (getifaddrs(&ifap) != 0) {
        bl_si_set_error("getifaddrs failed: %s", strerror(errno));
        return -BL_SYSINFO_LIVE_ERR_OS;
    }
    uint32_t count = 0u;
    for (struct ifaddrs *ifa = ifap; ifa != NULL; ifa = ifa->ifa_next) {
        if (bl_si_is_link_if(ifa)) {
            if (count == BL_SI_MAX_NETIFS) {
                break;
            }
            count += 1u;
        }
    }
    freeifaddrs(ifap);
    return (int32_t)count;
#else
    bl_si_set_error("netif_count unsupported on this platform");
    return -BL_SYSINFO_LIVE_ERR_UNSUPPORTED;
#endif
}

int32_t bl_sysinfo_live_netif_info(
    uint32_t index,
    uint8_t *out_name,
    size_t name_cap,
    uint64_t *out_rx_bytes,
    uint64_t *out_tx_bytes,
    uint32_t *out_is_up) {
    bl_si_clear_error();
    if (out_name == NULL || name_cap == 0u ||
        out_rx_bytes == NULL || out_tx_bytes == NULL || out_is_up == NULL) {
        bl_si_set_error("netif_info output pointer is NULL or name_cap is 0");
        return -BL_SYSINFO_LIVE_ERR_INVALID;
    }
#if defined(__APPLE__) || defined(__linux__)
    struct ifaddrs *ifap = NULL;
    if (getifaddrs(&ifap) != 0) {
        bl_si_set_error("getifaddrs failed: %s", strerror(errno));
        return -BL_SYSINFO_LIVE_ERR_OS;
    }
    uint32_t cur = 0u;
    const struct ifaddrs *target = NULL;
    for (struct ifaddrs *ifa = ifap; ifa != NULL; ifa = ifa->ifa_next) {
        if (bl_si_is_link_if(ifa)) {
            if (cur == index) {
                target = ifa;
                break;
            }
            cur += 1u;
            if (cur >= BL_SI_MAX_NETIFS) {
                break;
            }
        }
    }
    if (target == NULL) {
        freeifaddrs(ifap);
        bl_si_set_error("network interface index %u out of range", (unsigned)index);
        return -BL_SYSINFO_LIVE_ERR_RANGE;
    }
    size_t nlen = strlen(target->ifa_name);
    if (nlen > name_cap || nlen > (size_t)INT32_MAX) {
        freeifaddrs(ifap);
        bl_si_set_error("network interface name exceeds buffer capacity");
        return -BL_SYSINFO_LIVE_ERR_RANGE;
    }
    memcpy(out_name, target->ifa_name, nlen);
    uint64_t rx = 0u;
    uint64_t tx = 0u;
#if defined(__APPLE__)
    if (target->ifa_data != NULL) {
        const struct if_data *d = (const struct if_data *)target->ifa_data;
        rx = (uint64_t)d->ifi_ibytes;
        tx = (uint64_t)d->ifi_obytes;
    }
#elif defined(__linux__)
    if (target->ifa_data != NULL) {
        const struct rtnl_link_stats *s = (const struct rtnl_link_stats *)target->ifa_data;
        rx = (uint64_t)s->rx_bytes;
        tx = (uint64_t)s->tx_bytes;
    }
#endif
    uint32_t is_up = ((target->ifa_flags & IFF_UP) != 0) ? 1u : 0u;
    freeifaddrs(ifap);
    *out_rx_bytes = rx;
    *out_tx_bytes = tx;
    *out_is_up = is_up;
    return (int32_t)nlen;
#else
    (void)index;
    bl_si_set_error("netif_info unsupported on this platform");
    return -BL_SYSINFO_LIVE_ERR_UNSUPPORTED;
#endif
}

int32_t bl_sysinfo_live_cpu_ticks(
    uint64_t *out_user,
    uint64_t *out_sys,
    uint64_t *out_idle,
    uint64_t *out_nice) {
    bl_si_clear_error();
    if (out_user == NULL || out_sys == NULL || out_idle == NULL || out_nice == NULL) {
        bl_si_set_error("cpu_ticks output pointer is NULL");
        return BL_SYSINFO_LIVE_ERR_INVALID;
    }
#if defined(__APPLE__)
    mach_port_t host = mach_host_self();
    host_cpu_load_info_data_t cpu;
    memset(&cpu, 0, sizeof(cpu));
    mach_msg_type_number_t count = HOST_CPU_LOAD_INFO_COUNT;
    kern_return_t kr = host_statistics(host, HOST_CPU_LOAD_INFO, (host_info_t)&cpu, &count);
    mach_port_deallocate(mach_task_self(), host);
    if (kr != KERN_SUCCESS) {
        bl_si_set_error("host_statistics(HOST_CPU_LOAD_INFO) failed: %d", (int)kr);
        return BL_SYSINFO_LIVE_ERR_OS;
    }
    *out_user = (uint64_t)cpu.cpu_ticks[CPU_STATE_USER];
    *out_sys = (uint64_t)cpu.cpu_ticks[CPU_STATE_SYSTEM];
    *out_idle = (uint64_t)cpu.cpu_ticks[CPU_STATE_IDLE];
    *out_nice = (uint64_t)cpu.cpu_ticks[CPU_STATE_NICE];
    return BL_SYSINFO_LIVE_OK;
#elif defined(__linux__)
    FILE *fp = fopen("/proc/stat", "r");
    if (fp == NULL) {
        bl_si_set_error("fopen(/proc/stat) failed: %s", strerror(errno));
        return BL_SYSINFO_LIVE_ERR_OS;
    }
    unsigned long long user = 0ull;
    unsigned long long nice = 0ull;
    unsigned long long sys = 0ull;
    unsigned long long idle = 0ull;
    int got = fscanf(fp, "cpu %llu %llu %llu %llu", &user, &nice, &sys, &idle);
    fclose(fp);
    if (got != 4) {
        bl_si_set_error("failed to parse /proc/stat cpu ticks");
        return BL_SYSINFO_LIVE_ERR_OS;
    }
    *out_user = (uint64_t)user;
    *out_sys = (uint64_t)sys;
    *out_idle = (uint64_t)idle;
    *out_nice = (uint64_t)nice;
    return BL_SYSINFO_LIVE_OK;
#else
    bl_si_set_error("cpu_ticks unsupported on this platform");
    return BL_SYSINFO_LIVE_ERR_UNSUPPORTED;
#endif
}
