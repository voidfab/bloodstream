#include "midi_live_shim.h"

#include <limits.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#if defined(__APPLE__)
#include <CoreFoundation/CoreFoundation.h>
#include <CoreMIDI/CoreMIDI.h>
#include <pthread.h>
#endif

#define BL_ML_ERR_BUF_SIZE 512u
#define BL_ML_MAX_CLIENTS 64u
#define BL_ML_MAX_CLIENT_NAME 128u

static _Thread_local char g_last_error[BL_ML_ERR_BUF_SIZE];
static _Thread_local size_t g_last_error_len = 0u;

static void bl_ml_clear_error(void) {
    g_last_error[0] = '\0';
    g_last_error_len = 0u;
}

static void bl_ml_set_error(const char *fmt, ...) {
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

uint64_t bl_midi_live_last_error(uint8_t *buf, size_t len) {
    if (buf != NULL && len > 0u && g_last_error_len > 0u) {
        size_t n = g_last_error_len < len ? g_last_error_len : len;
        memcpy(buf, g_last_error, n);
    }
    return (uint64_t)g_last_error_len;
}

#if defined(__APPLE__)

static pthread_mutex_t g_client_lock = PTHREAD_MUTEX_INITIALIZER;
static uint64_t g_next_handle = 1u;
static struct {
    uint64_t handle;
    MIDIClientRef client;
} g_clients[BL_ML_MAX_CLIENTS];

static int32_t bl_ml_copy_endpoint_info(
    MIDIEndpointRef ep,
    int32_t *out_uid,
    uint8_t *out_name,
    size_t name_cap) {
    if (ep == 0u) {
        bl_ml_set_error("CoreMIDI endpoint handle is invalid");
        return -BL_MIDI_LIVE_ERR_OS;
    }
    SInt32 uid = 0;
    OSStatus uid_st = MIDIObjectGetIntegerProperty(ep, kMIDIPropertyUniqueID, &uid);
    if (uid_st != noErr) {
        uid = (SInt32)ep;
    }
    *out_uid = (int32_t)uid;

    if (name_cap == 0u) {
        return 0;
    }
    CFStringRef cf_name = NULL;
    OSStatus st = MIDIObjectGetStringProperty(ep, kMIDIPropertyName, &cf_name);
    if (st != noErr || cf_name == NULL) {
        if (cf_name != NULL) {
            CFRelease(cf_name);
        }
        return 0;
    }
    CFIndex max_buf = name_cap > (size_t)INT32_MAX ? (CFIndex)INT32_MAX : (CFIndex)name_cap;
    CFIndex used = 0;
    (void)CFStringGetBytes(
        cf_name,
        CFRangeMake(0, CFStringGetLength(cf_name)),
        kCFStringEncodingUTF8,
        '?',
        false,
        (UInt8 *)out_name,
        max_buf,
        &used);
    CFRelease(cf_name);
    if (used < 0) {
        return 0;
    }
    return (int32_t)used;
}

int32_t bl_midi_live_source_count(void) {
    bl_ml_clear_error();
    ItemCount count = MIDIGetNumberOfSources();
    if (count > (ItemCount)INT32_MAX) {
        bl_ml_set_error("CoreMIDI source count exceeds INT32_MAX");
        return -BL_MIDI_LIVE_ERR_RANGE;
    }
    return (int32_t)count;
}

int32_t bl_midi_live_source_info(
    uint32_t index,
    int32_t *out_uid,
    uint8_t *out_name,
    size_t name_cap) {
    bl_ml_clear_error();
    if (out_uid == NULL) {
        bl_ml_set_error("NULL out_uid in bl_midi_live_source_info");
        return -BL_MIDI_LIVE_ERR_INVALID;
    }
    if (out_name == NULL && name_cap > 0u) {
        bl_ml_set_error("NULL out_name with non-zero capacity");
        return -BL_MIDI_LIVE_ERR_INVALID;
    }
    ItemCount count = MIDIGetNumberOfSources();
    if ((ItemCount)index >= count) {
        bl_ml_set_error("MIDI source index %u out of range (count=%zu)", (unsigned)index, count);
        return -BL_MIDI_LIVE_ERR_RANGE;
    }
    MIDIEndpointRef ep = MIDIGetSource((ItemCount)index);
    return bl_ml_copy_endpoint_info(ep, out_uid, out_name, name_cap);
}

int32_t bl_midi_live_dest_count(void) {
    bl_ml_clear_error();
    ItemCount count = MIDIGetNumberOfDestinations();
    if (count > (ItemCount)INT32_MAX) {
        bl_ml_set_error("CoreMIDI destination count exceeds INT32_MAX");
        return -BL_MIDI_LIVE_ERR_RANGE;
    }
    return (int32_t)count;
}

int32_t bl_midi_live_dest_info(
    uint32_t index,
    int32_t *out_uid,
    uint8_t *out_name,
    size_t name_cap) {
    bl_ml_clear_error();
    if (out_uid == NULL) {
        bl_ml_set_error("NULL out_uid in bl_midi_live_dest_info");
        return -BL_MIDI_LIVE_ERR_INVALID;
    }
    if (out_name == NULL && name_cap > 0u) {
        bl_ml_set_error("NULL out_name with non-zero capacity");
        return -BL_MIDI_LIVE_ERR_INVALID;
    }
    ItemCount count = MIDIGetNumberOfDestinations();
    if ((ItemCount)index >= count) {
        bl_ml_set_error("MIDI destination index %u out of range (count=%zu)", (unsigned)index, count);
        return -BL_MIDI_LIVE_ERR_RANGE;
    }
    MIDIEndpointRef ep = MIDIGetDestination((ItemCount)index);
    return bl_ml_copy_endpoint_info(ep, out_uid, out_name, name_cap);
}

int32_t bl_midi_live_client_open(
    const uint8_t *name,
    size_t name_len,
    uint64_t *out_handle) {
    bl_ml_clear_error();
    if (out_handle == NULL) {
        bl_ml_set_error("NULL out_handle in bl_midi_live_client_open");
        return BL_MIDI_LIVE_ERR_INVALID;
    }
    *out_handle = 0u;
    if (name == NULL || name_len == 0u) {
        bl_ml_set_error("MIDI client name must be non-empty");
        return BL_MIDI_LIVE_ERR_INVALID;
    }
    if (name_len > BL_ML_MAX_CLIENT_NAME) {
        bl_ml_set_error("MIDI client name exceeds %u bytes", (unsigned)BL_ML_MAX_CLIENT_NAME);
        return BL_MIDI_LIVE_ERR_RANGE;
    }

    CFStringRef cf_name = CFStringCreateWithBytes(
        kCFAllocatorDefault,
        (const UInt8 *)name,
        (CFIndex)name_len,
        kCFStringEncodingUTF8,
        false);
    if (cf_name == NULL) {
        bl_ml_set_error("Invalid UTF-8 MIDI client name");
        return BL_MIDI_LIVE_ERR_INVALID;
    }

    MIDIClientRef client = 0u;
    OSStatus st = MIDIClientCreate(cf_name, NULL, NULL, &client);
    CFRelease(cf_name);
    if (st != noErr || client == 0u) {
        bl_ml_set_error("MIDIClientCreate failed: %d", (int)st);
        return BL_MIDI_LIVE_ERR_OS;
    }

    pthread_mutex_lock(&g_client_lock);
    for (size_t i = 0u; i < BL_ML_MAX_CLIENTS; i++) {
        if (g_clients[i].handle == 0u) {
            uint64_t h = g_next_handle++;
            if (h == 0u) {
                h = g_next_handle++;
            }
            g_clients[i].handle = h;
            g_clients[i].client = client;
            pthread_mutex_unlock(&g_client_lock);
            *out_handle = h;
            return BL_MIDI_LIVE_OK;
        }
    }
    pthread_mutex_unlock(&g_client_lock);

    (void)MIDIClientDispose(client);
    bl_ml_set_error("Maximum open CoreMIDI client handles reached");
    return BL_MIDI_LIVE_ERR_STATE;
}

int32_t bl_midi_live_client_close(uint64_t handle) {
    bl_ml_clear_error();
    if (handle == 0u) {
        return BL_MIDI_LIVE_ERR_INVALID;
    }
    MIDIClientRef client = 0u;
    pthread_mutex_lock(&g_client_lock);
    for (size_t i = 0u; i < BL_ML_MAX_CLIENTS; i++) {
        if (g_clients[i].handle == handle) {
            client = g_clients[i].client;
            g_clients[i].handle = 0u;
            g_clients[i].client = 0u;
            break;
        }
    }
    pthread_mutex_unlock(&g_client_lock);
    if (client == 0u) {
        return BL_MIDI_LIVE_ERR_INVALID;
    }
    OSStatus st = MIDIClientDispose(client);
    if (st != noErr) {
        bl_ml_set_error("MIDIClientDispose failed: %d", (int)st);
        return BL_MIDI_LIVE_ERR_OS;
    }
    return BL_MIDI_LIVE_OK;
}

#else

int32_t bl_midi_live_source_count(void) {
    bl_ml_set_error("CoreMIDI unavailable on this platform");
    return -BL_MIDI_LIVE_ERR_UNSUPPORTED;
}

int32_t bl_midi_live_source_info(
    uint32_t index,
    int32_t *out_uid,
    uint8_t *out_name,
    size_t name_cap) {
    (void)index;
    (void)out_uid;
    (void)out_name;
    (void)name_cap;
    bl_ml_set_error("CoreMIDI unavailable on this platform");
    return -BL_MIDI_LIVE_ERR_UNSUPPORTED;
}

int32_t bl_midi_live_dest_count(void) {
    bl_ml_set_error("CoreMIDI unavailable on this platform");
    return -BL_MIDI_LIVE_ERR_UNSUPPORTED;
}

int32_t bl_midi_live_dest_info(
    uint32_t index,
    int32_t *out_uid,
    uint8_t *out_name,
    size_t name_cap) {
    (void)index;
    (void)out_uid;
    (void)out_name;
    (void)name_cap;
    bl_ml_set_error("CoreMIDI unavailable on this platform");
    return -BL_MIDI_LIVE_ERR_UNSUPPORTED;
}

int32_t bl_midi_live_client_open(
    const uint8_t *name,
    size_t name_len,
    uint64_t *out_handle) {
    (void)name;
    (void)name_len;
    if (out_handle != NULL) {
        *out_handle = 0u;
    }
    bl_ml_set_error("CoreMIDI unavailable on this platform");
    return BL_MIDI_LIVE_ERR_UNSUPPORTED;
}

int32_t bl_midi_live_client_close(uint64_t handle) {
    (void)handle;
    bl_ml_set_error("CoreMIDI unavailable on this platform");
    return BL_MIDI_LIVE_ERR_UNSUPPORTED;
}

#endif
