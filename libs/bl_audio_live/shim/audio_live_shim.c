#include "audio_live_shim.h"

#include <limits.h>
#include <math.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(__APPLE__)
#include <AudioToolbox/AudioToolbox.h>
#include <CoreAudio/CoreAudio.h>
#include <CoreFoundation/CoreFoundation.h>
#include <pthread.h>
#endif

#define BM_AL_MAX_DEVICES 1024u
#define BM_AL_MAX_CAPTURES 64u
#define BM_AL_MAX_CHANNELS 64u
#define BM_AL_MIN_SAMPLE_RATE 8000.0
#define BM_AL_MAX_SAMPLE_RATE 384000.0
#define BM_AL_MIN_RING_FRAMES 2u
#define BM_AL_MAX_RING_FRAMES 1048576u
#define BM_AL_MAX_RING_BYTES (64u * 1024u * 1024u)
#define BM_AL_AQ_BUFFERS 3u
#define BM_AL_AQ_FRAMES 512u
#define BM_AL_ERR_BUF_SIZE 512u

static _Thread_local char g_last_error[BM_AL_ERR_BUF_SIZE];
static _Thread_local size_t g_last_error_len = 0u;

static void bm_al_clear_error(void) {
    g_last_error[0] = '\0';
    g_last_error_len = 0u;
}

static void bm_al_set_error(const char *fmt, ...) {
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

static bool bm_al_is_pow2_u64(uint64_t v) {
    return v != 0u && (v & (v - 1u)) == 0u;
}

uint64_t bm_audio_live_last_error(uint8_t *buf, size_t len) {
    if (buf != NULL && len > 0u && g_last_error_len > 0u) {
        size_t n = g_last_error_len < len ? g_last_error_len : len;
        memcpy(buf, g_last_error, n);
    }
    return (uint64_t)g_last_error_len;
}

#if defined(__APPLE__)

static OSStatus bm_al_fetch_devices(AudioDeviceID **out_ids, uint32_t *out_count) {
    *out_ids = NULL;
    *out_count = 0u;

    AudioObjectPropertyAddress addr = {
        kAudioHardwarePropertyDevices,
        kAudioObjectPropertyScopeGlobal,
        kAudioObjectPropertyElementMain
    };
    UInt32 data_size = 0u;
    OSStatus st = AudioObjectGetPropertyDataSize(kAudioObjectSystemObject, &addr, 0u, NULL, &data_size);
    if (st != noErr) {
        bm_al_set_error("AudioObjectGetPropertyDataSize(Devices) failed: %d", (int)st);
        return st;
    }
    if (data_size == 0u) {
        return noErr;
    }
    if (data_size % sizeof(AudioDeviceID) != 0u) {
        bm_al_set_error("Invalid device list size: %u", (unsigned)data_size);
        return kAudioHardwareUnspecifiedError;
    }
    uint32_t count = (uint32_t)(data_size / sizeof(AudioDeviceID));
    if (count > BM_AL_MAX_DEVICES) {
        count = BM_AL_MAX_DEVICES;
        data_size = count * (UInt32)sizeof(AudioDeviceID);
    }
    AudioDeviceID *ids = (AudioDeviceID *)malloc(data_size);
    if (ids == NULL) {
        bm_al_set_error("Out of memory allocating device list");
        return -1;
    }
    UInt32 read_size = data_size;
    st = AudioObjectGetPropertyData(kAudioObjectSystemObject, &addr, 0u, NULL, &read_size, ids);
    if (st != noErr) {
        free(ids);
        bm_al_set_error("AudioObjectGetPropertyData(Devices) failed: %d", (int)st);
        return st;
    }
    uint32_t actual = (uint32_t)(read_size / sizeof(AudioDeviceID));
    if (actual > count) {
        actual = count;
    }
    *out_ids = ids;
    *out_count = actual;
    return noErr;
}

static uint32_t bm_al_channel_count(AudioDeviceID dev_id, AudioObjectPropertyScope scope) {
    AudioObjectPropertyAddress addr = {
        kAudioDevicePropertyStreamConfiguration,
        scope,
        kAudioObjectPropertyElementMain
    };
    UInt32 size = 0u;
    OSStatus st = AudioObjectGetPropertyDataSize(dev_id, &addr, 0u, NULL, &size);
    if (st != noErr || size < offsetof(AudioBufferList, mBuffers)) {
        return 0u;
    }
    AudioBufferList *abl = (AudioBufferList *)malloc(size);
    if (abl == NULL) {
        return 0u;
    }
    UInt32 read_size = size;
    st = AudioObjectGetPropertyData(dev_id, &addr, 0u, NULL, &read_size, abl);
    if (st != noErr || read_size < offsetof(AudioBufferList, mBuffers)) {
        free(abl);
        return 0u;
    }
    size_t avail = (size_t)read_size - offsetof(AudioBufferList, mBuffers);
    size_t max_bufs = avail / sizeof(AudioBuffer);
    size_t num_bufs = (size_t)abl->mNumberBuffers;
    if (num_bufs > max_bufs) {
        num_bufs = max_bufs;
    }
    uint64_t total = 0u;
    for (size_t i = 0u; i < num_bufs; i++) {
        total += (uint64_t)abl->mBuffers[i].mNumberChannels;
        if (total > UINT32_MAX) {
            total = UINT32_MAX;
            break;
        }
    }
    free(abl);
    return (uint32_t)total;
}

static double bm_al_sample_rate(AudioDeviceID dev_id) {
    AudioObjectPropertyAddress addr = {
        kAudioDevicePropertyNominalSampleRate,
        kAudioObjectPropertyScopeGlobal,
        kAudioObjectPropertyElementMain
    };
    Float64 sr = 0.0;
    UInt32 size = (UInt32)sizeof(sr);
    OSStatus st = AudioObjectGetPropertyData(dev_id, &addr, 0u, NULL, &size, &sr);
    if (st != noErr || !isfinite(sr) || sr < 0.0) {
        return 0.0;
    }
    return (double)sr;
}

static int32_t bm_al_copy_name(AudioDeviceID dev_id, uint8_t *out_buf, size_t cap) {
    if (out_buf == NULL && cap > 0u) {
        bm_al_set_error("NULL name buffer with non-zero capacity");
        return -BM_AUDIO_LIVE_ERR_INVALID;
    }
    if (cap == 0u) {
        return 0;
    }
    AudioObjectPropertyAddress addr = {
        kAudioDevicePropertyDeviceNameCFString,
        kAudioObjectPropertyScopeGlobal,
        kAudioObjectPropertyElementMain
    };
    CFStringRef cf_name = NULL;
    UInt32 size = (UInt32)sizeof(cf_name);
    OSStatus st = AudioObjectGetPropertyData(dev_id, &addr, 0u, NULL, &size, &cf_name);
    if (st != noErr || cf_name == NULL) {
        if (cf_name != NULL) {
            CFRelease(cf_name);
        }
        return 0;
    }
    CFIndex max_buf = cap > (size_t)INT32_MAX ? (CFIndex)INT32_MAX : (CFIndex)cap;
    CFIndex used = 0;
    CFIndex converted = CFStringGetBytes(
        cf_name,
        CFRangeMake(0, CFStringGetLength(cf_name)),
        kCFStringEncodingUTF8,
        '?',
        false,
        (UInt8 *)out_buf,
        max_buf,
        &used);
    CFRelease(cf_name);
    (void)converted;
    if (used < 0) {
        return 0;
    }
    return (int32_t)used;
}

int32_t bm_audio_live_device_count(void) {
    bm_al_clear_error();
    AudioDeviceID *ids = NULL;
    uint32_t count = 0u;
    OSStatus st = bm_al_fetch_devices(&ids, &count);
    free(ids);
    if (st != noErr) {
        return -BM_AUDIO_LIVE_ERR_OS;
    }
    if (count > (uint32_t)INT32_MAX) {
        return -BM_AUDIO_LIVE_ERR_RANGE;
    }
    return (int32_t)count;
}

int32_t bm_audio_live_device_info(
    uint32_t index,
    uint32_t *out_id,
    uint32_t *out_in_ch,
    uint32_t *out_out_ch,
    double *out_sample_rate,
    uint8_t *out_name_buf,
    size_t name_cap) {
    bm_al_clear_error();
    if (out_id == NULL || out_in_ch == NULL || out_out_ch == NULL || out_sample_rate == NULL) {
        bm_al_set_error("NULL output pointer in bm_audio_live_device_info");
        return -BM_AUDIO_LIVE_ERR_INVALID;
    }
    if (out_name_buf == NULL && name_cap > 0u) {
        bm_al_set_error("NULL name buffer with non-zero capacity");
        return -BM_AUDIO_LIVE_ERR_INVALID;
    }

    AudioDeviceID *ids = NULL;
    uint32_t count = 0u;
    OSStatus st = bm_al_fetch_devices(&ids, &count);
    if (st != noErr) {
        free(ids);
        return -BM_AUDIO_LIVE_ERR_OS;
    }
    if (index >= count) {
        free(ids);
        bm_al_set_error("Device index %u out of range (count=%u)", (unsigned)index, (unsigned)count);
        return -BM_AUDIO_LIVE_ERR_RANGE;
    }
    AudioDeviceID dev_id = ids[index];
    free(ids);

    *out_id = (uint32_t)dev_id;
    *out_in_ch = bm_al_channel_count(dev_id, kAudioDevicePropertyScopeInput);
    *out_out_ch = bm_al_channel_count(dev_id, kAudioDevicePropertyScopeOutput);
    *out_sample_rate = bm_al_sample_rate(dev_id);
    return bm_al_copy_name(dev_id, out_name_buf, name_cap);
}

static uint32_t bm_al_default_device(AudioObjectPropertySelector selector) {
    bm_al_clear_error();
    AudioObjectPropertyAddress addr = {
        selector,
        kAudioObjectPropertyScopeGlobal,
        kAudioObjectPropertyElementMain
    };
    AudioDeviceID dev_id = kAudioObjectUnknown;
    UInt32 size = (UInt32)sizeof(dev_id);
    OSStatus st = AudioObjectGetPropertyData(kAudioObjectSystemObject, &addr, 0u, NULL, &size, &dev_id);
    if (st != noErr || size != (UInt32)sizeof(dev_id)) {
        return 0u;
    }
    return (uint32_t)dev_id;
}

uint32_t bm_audio_live_default_input_id(void) {
    return bm_al_default_device(kAudioHardwarePropertyDefaultInputDevice);
}

uint32_t bm_audio_live_default_output_id(void) {
    return bm_al_default_device(kAudioHardwarePropertyDefaultOutputDevice);
}

typedef struct BmAudioLiveCapture {
    AudioQueueRef queue;
    AudioQueueBufferRef buffers[BM_AL_AQ_BUFFERS];
    float *ring;
    uint64_t cap_frames;
    uint64_t mask;
    uint32_t channels;
    double sample_rate;
    atomic_uint_fast64_t read_pos;
    atomic_uint_fast64_t write_pos;
    atomic_uint_fast64_t dropped_frames;
    atomic_int running;
    bool buffers_enqueued;
} BmAudioLiveCapture;

static pthread_mutex_t g_cap_lock = PTHREAD_MUTEX_INITIALIZER;
static uint64_t g_next_handle = 1u;
static struct {
    uint64_t handle;
    BmAudioLiveCapture *ctx;
} g_cap_table[BM_AL_MAX_CAPTURES];

static BmAudioLiveCapture *bm_al_lookup_locked(uint64_t handle) {
    if (handle == 0u) {
        return NULL;
    }
    for (size_t i = 0u; i < BM_AL_MAX_CAPTURES; i++) {
        if (g_cap_table[i].handle == handle) {
            return g_cap_table[i].ctx;
        }
    }
    return NULL;
}

static uint64_t bm_al_insert_handle(BmAudioLiveCapture *ctx) {
    pthread_mutex_lock(&g_cap_lock);
    for (size_t i = 0u; i < BM_AL_MAX_CAPTURES; i++) {
        if (g_cap_table[i].handle == 0u) {
            uint64_t h = g_next_handle++;
            if (h == 0u) {
                h = g_next_handle++;
            }
            g_cap_table[i].handle = h;
            g_cap_table[i].ctx = ctx;
            pthread_mutex_unlock(&g_cap_lock);
            return h;
        }
    }
    pthread_mutex_unlock(&g_cap_lock);
    return 0u;
}

static BmAudioLiveCapture *bm_al_remove_handle(uint64_t handle) {
    if (handle == 0u) {
        return NULL;
    }
    pthread_mutex_lock(&g_cap_lock);
    for (size_t i = 0u; i < BM_AL_MAX_CAPTURES; i++) {
        if (g_cap_table[i].handle == handle) {
            BmAudioLiveCapture *ctx = g_cap_table[i].ctx;
            g_cap_table[i].handle = 0u;
            g_cap_table[i].ctx = NULL;
            pthread_mutex_unlock(&g_cap_lock);
            return ctx;
        }
    }
    pthread_mutex_unlock(&g_cap_lock);
    return NULL;
}

static void bm_al_input_callback(
    void *user_data,
    AudioQueueRef in_aq,
    AudioQueueBufferRef in_buf,
    const AudioTimeStamp *in_start_time,
    UInt32 in_num_packets,
    const AudioStreamPacketDescription *in_packet_descs) {
    (void)in_start_time;
    (void)in_num_packets;
    (void)in_packet_descs;

    BmAudioLiveCapture *ctx = (BmAudioLiveCapture *)user_data;
    if (ctx == NULL || in_buf == NULL) {
        return;
    }
    uint32_t ch = ctx->channels;
    uint32_t bytes_per_frame = ch * (uint32_t)sizeof(float);
    if (ch > 0u && bytes_per_frame > 0u && in_buf->mAudioData != NULL && in_buf->mAudioDataByteSize > 0u) {
        uint64_t in_frames = (uint64_t)(in_buf->mAudioDataByteSize / bytes_per_frame);
        const float *src = (const float *)in_buf->mAudioData;

        uint64_t w = atomic_load_explicit(&ctx->write_pos, memory_order_relaxed);
        uint64_t r = atomic_load_explicit(&ctx->read_pos, memory_order_acquire);
        uint64_t used = w - r;
        uint64_t free_frames = used < ctx->cap_frames ? (ctx->cap_frames - used) : 0u;
        uint64_t to_copy = in_frames < free_frames ? in_frames : free_frames;

        if (to_copy > 0u) {
            uint64_t idx = w & ctx->mask;
            uint64_t first = ctx->cap_frames - idx;
            if (first > to_copy) {
                first = to_copy;
            }
            uint64_t second = to_copy - first;
            memcpy(ctx->ring + idx * (uint64_t)ch, src, (size_t)(first * (uint64_t)ch) * sizeof(float));
            if (second > 0u) {
                memcpy(ctx->ring, src + first * (uint64_t)ch, (size_t)(second * (uint64_t)ch) * sizeof(float));
            }
            atomic_store_explicit(&ctx->write_pos, w + to_copy, memory_order_release);
        }
        if (in_frames > to_copy) {
            atomic_fetch_add_explicit(&ctx->dropped_frames, in_frames - to_copy, memory_order_relaxed);
        }
    }

    if (atomic_load_explicit(&ctx->running, memory_order_acquire) != 0) {
        (void)AudioQueueEnqueueBuffer(in_aq, in_buf, 0u, NULL);
    }
}

static void bm_al_destroy_capture(BmAudioLiveCapture *ctx) {
    if (ctx == NULL) {
        return;
    }
    atomic_store_explicit(&ctx->running, 0, memory_order_release);
    if (ctx->queue != NULL) {
        (void)AudioQueueStop(ctx->queue, true);
        (void)AudioQueueDispose(ctx->queue, true);
        ctx->queue = NULL;
    }
    free(ctx->ring);
    ctx->ring = NULL;
    free(ctx);
}

int32_t bm_audio_live_capture_open(
    uint32_t device_id,
    double sample_rate,
    uint32_t channels,
    uint64_t ring_capacity_frames,
    uint64_t *out_handle) {
    bm_al_clear_error();
    if (out_handle == NULL) {
        bm_al_set_error("NULL out_handle in bm_audio_live_capture_open");
        return BM_AUDIO_LIVE_ERR_INVALID;
    }
    *out_handle = 0u;

    if (!isfinite(sample_rate) || sample_rate < BM_AL_MIN_SAMPLE_RATE || sample_rate > BM_AL_MAX_SAMPLE_RATE) {
        bm_al_set_error("Invalid sample rate: %.2f", sample_rate);
        return BM_AUDIO_LIVE_ERR_RANGE;
    }
    if (channels == 0u || channels > BM_AL_MAX_CHANNELS) {
        bm_al_set_error("Invalid channel count: %u", (unsigned)channels);
        return BM_AUDIO_LIVE_ERR_RANGE;
    }
    if (ring_capacity_frames < BM_AL_MIN_RING_FRAMES
        || ring_capacity_frames > BM_AL_MAX_RING_FRAMES
        || !bm_al_is_pow2_u64(ring_capacity_frames)) {
        bm_al_set_error("Ring capacity must be power of two in [%u, %u]", BM_AL_MIN_RING_FRAMES, BM_AL_MAX_RING_FRAMES);
        return BM_AUDIO_LIVE_ERR_RANGE;
    }
    if (ring_capacity_frames > SIZE_MAX / ((size_t)channels * sizeof(float))) {
        bm_al_set_error("Ring buffer size overflow");
        return BM_AUDIO_LIVE_ERR_RANGE;
    }
    size_t ring_bytes = (size_t)ring_capacity_frames * (size_t)channels * sizeof(float);
    if (ring_bytes > BM_AL_MAX_RING_BYTES) {
        bm_al_set_error("Ring buffer exceeds %u bytes", (unsigned)BM_AL_MAX_RING_BYTES);
        return BM_AUDIO_LIVE_ERR_RANGE;
    }

    BmAudioLiveCapture *ctx = (BmAudioLiveCapture *)calloc(1u, sizeof(BmAudioLiveCapture));
    if (ctx == NULL) {
        bm_al_set_error("Out of memory allocating capture context");
        return BM_AUDIO_LIVE_ERR_NO_MEM;
    }
    ctx->ring = (float *)calloc((size_t)ring_capacity_frames * (size_t)channels, sizeof(float));
    if (ctx->ring == NULL) {
        free(ctx);
        bm_al_set_error("Out of memory allocating ring buffer");
        return BM_AUDIO_LIVE_ERR_NO_MEM;
    }
    ctx->cap_frames = ring_capacity_frames;
    ctx->mask = ring_capacity_frames - 1u;
    ctx->channels = channels;
    ctx->sample_rate = sample_rate;
    atomic_init(&ctx->read_pos, 0u);
    atomic_init(&ctx->write_pos, 0u);
    atomic_init(&ctx->dropped_frames, 0u);
    atomic_init(&ctx->running, 0);

    AudioStreamBasicDescription asbd;
    memset(&asbd, 0, sizeof(asbd));
    asbd.mSampleRate = sample_rate;
    asbd.mFormatID = kAudioFormatLinearPCM;
    asbd.mFormatFlags = kLinearPCMFormatFlagIsFloat | kLinearPCMFormatFlagIsPacked;
    asbd.mBitsPerChannel = 32u;
    asbd.mChannelsPerFrame = channels;
    asbd.mBytesPerFrame = channels * (uint32_t)sizeof(float);
    asbd.mFramesPerPacket = 1u;
    asbd.mBytesPerPacket = asbd.mBytesPerFrame;

    OSStatus st = AudioQueueNewInput(&asbd, bm_al_input_callback, ctx, NULL, NULL, 0u, &ctx->queue);
    if (st != noErr || ctx->queue == NULL) {
        bm_al_set_error("AudioQueueNewInput failed: %d", (int)st);
        bm_al_destroy_capture(ctx);
        return BM_AUDIO_LIVE_ERR_OS;
    }

    if (device_id != 0u) {
        AudioObjectPropertyAddress uid_addr = {
            kAudioDevicePropertyDeviceUID,
            kAudioObjectPropertyScopeGlobal,
            kAudioObjectPropertyElementMain
        };
        CFStringRef uid = NULL;
        UInt32 uid_size = (UInt32)sizeof(uid);
        st = AudioObjectGetPropertyData((AudioDeviceID)device_id, &uid_addr, 0u, NULL, &uid_size, &uid);
        if (st != noErr || uid == NULL) {
            if (uid != NULL) {
                CFRelease(uid);
            }
            bm_al_set_error("Failed to query device UID for %u: %d", (unsigned)device_id, (int)st);
            bm_al_destroy_capture(ctx);
            return BM_AUDIO_LIVE_ERR_OS;
        }
        st = AudioQueueSetProperty(ctx->queue, kAudioQueueProperty_CurrentDevice, &uid, (UInt32)sizeof(uid));
        CFRelease(uid);
        if (st != noErr) {
            bm_al_set_error("AudioQueueSetProperty(CurrentDevice) failed: %d", (int)st);
            bm_al_destroy_capture(ctx);
            return BM_AUDIO_LIVE_ERR_OS;
        }
    }

    uint64_t buf_frames = BM_AL_AQ_FRAMES;
    if (buf_frames > ring_capacity_frames) {
        buf_frames = ring_capacity_frames;
    }
    uint64_t buf_bytes64 = buf_frames * (uint64_t)asbd.mBytesPerFrame;
    if (buf_bytes64 == 0u || buf_bytes64 > UINT32_MAX) {
        bm_al_set_error("Invalid AudioQueue buffer size");
        bm_al_destroy_capture(ctx);
        return BM_AUDIO_LIVE_ERR_RANGE;
    }
    UInt32 buf_bytes = (UInt32)buf_bytes64;
    for (size_t i = 0u; i < BM_AL_AQ_BUFFERS; i++) {
        st = AudioQueueAllocateBuffer(ctx->queue, buf_bytes, &ctx->buffers[i]);
        if (st != noErr || ctx->buffers[i] == NULL) {
            bm_al_set_error("AudioQueueAllocateBuffer failed: %d", (int)st);
            bm_al_destroy_capture(ctx);
            return BM_AUDIO_LIVE_ERR_OS;
        }
    }

    uint64_t handle = bm_al_insert_handle(ctx);
    if (handle == 0u) {
        bm_al_set_error("Maximum open live capture handles reached");
        bm_al_destroy_capture(ctx);
        return BM_AUDIO_LIVE_ERR_STATE;
    }
    *out_handle = handle;
    return BM_AUDIO_LIVE_OK;
}

int32_t bm_audio_live_capture_start(uint64_t handle) {
    bm_al_clear_error();
    pthread_mutex_lock(&g_cap_lock);
    BmAudioLiveCapture *ctx = bm_al_lookup_locked(handle);
    if (ctx == NULL) {
        pthread_mutex_unlock(&g_cap_lock);
        bm_al_set_error("Invalid capture handle");
        return BM_AUDIO_LIVE_ERR_INVALID;
    }
    if (atomic_load_explicit(&ctx->running, memory_order_acquire) != 0) {
        pthread_mutex_unlock(&g_cap_lock);
        return BM_AUDIO_LIVE_OK;
    }
    atomic_store_explicit(&ctx->running, 1, memory_order_release);
    if (!ctx->buffers_enqueued) {
        for (size_t i = 0u; i < BM_AL_AQ_BUFFERS; i++) {
            OSStatus st = AudioQueueEnqueueBuffer(ctx->queue, ctx->buffers[i], 0u, NULL);
            if (st != noErr) {
                atomic_store_explicit(&ctx->running, 0, memory_order_release);
                pthread_mutex_unlock(&g_cap_lock);
                bm_al_set_error("AudioQueueEnqueueBuffer failed: %d", (int)st);
                return BM_AUDIO_LIVE_ERR_OS;
            }
        }
        ctx->buffers_enqueued = true;
    }
    OSStatus st = AudioQueueStart(ctx->queue, NULL);
    if (st != noErr) {
        atomic_store_explicit(&ctx->running, 0, memory_order_release);
        ctx->buffers_enqueued = false;
        pthread_mutex_unlock(&g_cap_lock);
        bm_al_set_error("AudioQueueStart failed: %d", (int)st);
        return BM_AUDIO_LIVE_ERR_OS;
    }
    pthread_mutex_unlock(&g_cap_lock);
    return BM_AUDIO_LIVE_OK;
}

uint64_t bm_audio_live_capture_read_f32(uint64_t handle, float *out_samples, size_t out_count) {
    if (out_samples == NULL || out_count == 0u) {
        return 0u;
    }
    pthread_mutex_lock(&g_cap_lock);
    BmAudioLiveCapture *ctx = bm_al_lookup_locked(handle);
    if (ctx == NULL || ctx->channels == 0u) {
        pthread_mutex_unlock(&g_cap_lock);
        return 0u;
    }
    uint64_t ch = (uint64_t)ctx->channels;
    uint64_t max_frames = (uint64_t)out_count / ch;
    if (max_frames == 0u) {
        pthread_mutex_unlock(&g_cap_lock);
        return 0u;
    }
    uint64_t r = atomic_load_explicit(&ctx->read_pos, memory_order_relaxed);
    uint64_t w = atomic_load_explicit(&ctx->write_pos, memory_order_acquire);
    uint64_t avail = w - r;
    uint64_t to_read = avail < max_frames ? avail : max_frames;
    if (to_read > 0u) {
        uint64_t idx = r & ctx->mask;
        uint64_t first = ctx->cap_frames - idx;
        if (first > to_read) {
            first = to_read;
        }
        uint64_t second = to_read - first;
        memcpy(out_samples, ctx->ring + idx * ch, (size_t)(first * ch) * sizeof(float));
        if (second > 0u) {
            memcpy(out_samples + first * ch, ctx->ring, (size_t)(second * ch) * sizeof(float));
        }
        atomic_store_explicit(&ctx->read_pos, r + to_read, memory_order_release);
    }
    pthread_mutex_unlock(&g_cap_lock);
    return to_read;
}

uint64_t bm_audio_live_capture_dropped_frames(uint64_t handle) {
    pthread_mutex_lock(&g_cap_lock);
    BmAudioLiveCapture *ctx = bm_al_lookup_locked(handle);
    uint64_t dropped = ctx != NULL ? atomic_load_explicit(&ctx->dropped_frames, memory_order_relaxed) : 0u;
    pthread_mutex_unlock(&g_cap_lock);
    return dropped;
}

int32_t bm_audio_live_capture_stop(uint64_t handle) {
    bm_al_clear_error();
    pthread_mutex_lock(&g_cap_lock);
    BmAudioLiveCapture *ctx = bm_al_lookup_locked(handle);
    if (ctx == NULL) {
        pthread_mutex_unlock(&g_cap_lock);
        bm_al_set_error("Invalid capture handle");
        return BM_AUDIO_LIVE_ERR_INVALID;
    }
    atomic_store_explicit(&ctx->running, 0, memory_order_release);
    OSStatus st = AudioQueueStop(ctx->queue, true);
    ctx->buffers_enqueued = false;
    pthread_mutex_unlock(&g_cap_lock);
    if (st != noErr) {
        bm_al_set_error("AudioQueueStop failed: %d", (int)st);
        return BM_AUDIO_LIVE_ERR_OS;
    }
    return BM_AUDIO_LIVE_OK;
}

int32_t bm_audio_live_capture_close(uint64_t handle) {
    bm_al_clear_error();
    BmAudioLiveCapture *ctx = bm_al_remove_handle(handle);
    if (ctx == NULL) {
        return BM_AUDIO_LIVE_ERR_INVALID;
    }
    bm_al_destroy_capture(ctx);
    return BM_AUDIO_LIVE_OK;
}

#else

int32_t bm_audio_live_device_count(void) {
    bm_al_set_error("CoreAudio unavailable on this platform");
    return -BM_AUDIO_LIVE_ERR_UNSUPPORTED;
}

int32_t bm_audio_live_device_info(
    uint32_t index,
    uint32_t *out_id,
    uint32_t *out_in_ch,
    uint32_t *out_out_ch,
    double *out_sample_rate,
    uint8_t *out_name_buf,
    size_t name_cap) {
    (void)index;
    (void)out_id;
    (void)out_in_ch;
    (void)out_out_ch;
    (void)out_sample_rate;
    (void)out_name_buf;
    (void)name_cap;
    bm_al_set_error("CoreAudio unavailable on this platform");
    return -BM_AUDIO_LIVE_ERR_UNSUPPORTED;
}

uint32_t bm_audio_live_default_input_id(void) {
    return 0u;
}

uint32_t bm_audio_live_default_output_id(void) {
    return 0u;
}

int32_t bm_audio_live_capture_open(
    uint32_t device_id,
    double sample_rate,
    uint32_t channels,
    uint64_t ring_capacity_frames,
    uint64_t *out_handle) {
    (void)device_id;
    (void)sample_rate;
    (void)channels;
    (void)ring_capacity_frames;
    if (out_handle != NULL) {
        *out_handle = 0u;
    }
    bm_al_set_error("AudioToolbox capture unavailable on this platform");
    return BM_AUDIO_LIVE_ERR_UNSUPPORTED;
}

int32_t bm_audio_live_capture_start(uint64_t handle) {
    (void)handle;
    return BM_AUDIO_LIVE_ERR_UNSUPPORTED;
}

uint64_t bm_audio_live_capture_read_f32(uint64_t handle, float *out_samples, size_t out_count) {
    (void)handle;
    (void)out_samples;
    (void)out_count;
    return 0u;
}

uint64_t bm_audio_live_capture_dropped_frames(uint64_t handle) {
    (void)handle;
    return 0u;
}

int32_t bm_audio_live_capture_stop(uint64_t handle) {
    (void)handle;
    return BM_AUDIO_LIVE_ERR_UNSUPPORTED;
}

int32_t bm_audio_live_capture_close(uint64_t handle) {
    (void)handle;
    return BM_AUDIO_LIVE_ERR_UNSUPPORTED;
}

#endif
