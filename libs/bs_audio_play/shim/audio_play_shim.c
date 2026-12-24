#include "audio_play_shim.h"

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

#define BS_AP_MAX_QUEUES 64u
#define BS_AP_MIN_SAMPLE_RATE 8000.0
#define BS_AP_MAX_SAMPLE_RATE 384000.0
#define BS_AP_MIN_CHANNELS 1u
#define BS_AP_MAX_CHANNELS 8u
#define BS_AP_MIN_GAIN 0.0f
#define BS_AP_MAX_GAIN 2.0f
#define BS_AP_MIN_BUF_FRAMES 64u
#define BS_AP_MAX_BUF_FRAMES 65536u
#define BS_AP_MAX_BUFFER_BYTES (16u * 1024u * 1024u)
#define BS_AP_NUM_BUFFERS 4u
#define BS_AP_ERR_BUF_SIZE 512u

static _Thread_local char g_last_error[BS_AP_ERR_BUF_SIZE];
static _Thread_local size_t g_last_error_len = 0u;

static void bs_ap_clear_error(void) {
    g_last_error[0] = '\0';
    g_last_error_len = 0u;
}

static void bs_ap_set_error(const char *fmt, ...) {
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

uint64_t bs_audio_play_last_error(uint8_t *buf, size_t len) {
    if (buf != NULL && len > 0u && g_last_error_len > 0u) {
        size_t n = g_last_error_len < len ? g_last_error_len : len;
        memcpy(buf, g_last_error, n);
    }
    return (uint64_t)g_last_error_len;
}

#if defined(__APPLE__)

typedef struct BmAudioPlayQueue {
    AudioQueueRef queue;
    AudioQueueBufferRef buffers[BS_AP_NUM_BUFFERS];
    atomic_int buf_in_flight[BS_AP_NUM_BUFFERS];
    atomic_int queued_count;
    uint32_t channels;
    uint32_t buffer_frames;
    uint32_t buffer_bytes;
    double sample_rate;
    float gain;
} BmAudioPlayQueue;

static pthread_mutex_t g_play_lock = PTHREAD_MUTEX_INITIALIZER;
static uint64_t g_next_handle = 1u;
static struct {
    uint64_t handle;
    BmAudioPlayQueue *ctx;
} g_play_table[BS_AP_MAX_QUEUES];

static BmAudioPlayQueue *bs_ap_lookup_locked(uint64_t handle) {
    if (handle == 0u) {
        return NULL;
    }
    for (size_t i = 0u; i < BS_AP_MAX_QUEUES; i++) {
        if (g_play_table[i].handle == handle) {
            return g_play_table[i].ctx;
        }
    }
    return NULL;
}

static uint64_t bs_ap_insert_handle(BmAudioPlayQueue *ctx) {
    pthread_mutex_lock(&g_play_lock);
    for (size_t i = 0u; i < BS_AP_MAX_QUEUES; i++) {
        if (g_play_table[i].handle == 0u) {
            uint64_t h = g_next_handle++;
            if (h == 0u) {
                h = g_next_handle++;
            }
            g_play_table[i].handle = h;
            g_play_table[i].ctx = ctx;
            pthread_mutex_unlock(&g_play_lock);
            return h;
        }
    }
    pthread_mutex_unlock(&g_play_lock);
    return 0u;
}

static BmAudioPlayQueue *bs_ap_remove_handle(uint64_t handle) {
    if (handle == 0u) {
        return NULL;
    }
    pthread_mutex_lock(&g_play_lock);
    for (size_t i = 0u; i < BS_AP_MAX_QUEUES; i++) {
        if (g_play_table[i].handle == handle) {
            BmAudioPlayQueue *ctx = g_play_table[i].ctx;
            g_play_table[i].handle = 0u;
            g_play_table[i].ctx = NULL;
            pthread_mutex_unlock(&g_play_lock);
            return ctx;
        }
    }
    pthread_mutex_unlock(&g_play_lock);
    return NULL;
}

static void bs_ap_output_callback(
    void *user_data,
    AudioQueueRef in_aq,
    AudioQueueBufferRef in_buf) {
    (void)in_aq;
    BmAudioPlayQueue *ctx = (BmAudioPlayQueue *)user_data;
    if (ctx == NULL || in_buf == NULL) {
        return;
    }
    for (size_t i = 0u; i < BS_AP_NUM_BUFFERS; i++) {
        if (ctx->buffers[i] == in_buf) {
            int prev = atomic_exchange_explicit(&ctx->buf_in_flight[i], 0, memory_order_release);
            if (prev != 0) {
                int cur = atomic_fetch_sub_explicit(&ctx->queued_count, 1, memory_order_acq_rel);
                if (cur <= 0) {
                    atomic_store_explicit(&ctx->queued_count, 0, memory_order_release);
                }
            }
            break;
        }
    }
}

static void bs_ap_destroy_queue(BmAudioPlayQueue *ctx) {
    if (ctx == NULL) {
        return;
    }
    if (ctx->queue != NULL) {
        (void)AudioQueueStop(ctx->queue, true);
        (void)AudioQueueDispose(ctx->queue, true);
        ctx->queue = NULL;
    }
    free(ctx);
}

static int32_t bs_ap_enqueue_locked(
    BmAudioPlayQueue *ctx,
    const float *samples,
    size_t frame_count) {
    if (ctx == NULL || ctx->queue == NULL) {
        bs_ap_set_error("Invalid output queue handle");
        return BS_AUDIO_PLAY_ERR_INVALID;
    }
    if (samples == NULL) {
        bs_ap_set_error("NULL samples pointer in bs_audio_play_enqueue_f32");
        return BS_AUDIO_PLAY_ERR_INVALID;
    }
    if (frame_count == 0u) {
        bs_ap_set_error("frame_count must be positive");
        return BS_AUDIO_PLAY_ERR_RANGE;
    }
    if (frame_count > (size_t)ctx->buffer_frames) {
        bs_ap_set_error(
            "frame_count %zu exceeds queue buffer_frames %u",
            frame_count,
            (unsigned)ctx->buffer_frames);
        return BS_AUDIO_PLAY_ERR_RANGE;
    }
    size_t ch = (size_t)ctx->channels;
    if (ch == 0u || frame_count > SIZE_MAX / ch) {
        bs_ap_set_error("Sample count overflow");
        return BS_AUDIO_PLAY_ERR_RANGE;
    }
    size_t sample_count = frame_count * ch;
    if (sample_count > SIZE_MAX / sizeof(float)) {
        bs_ap_set_error("Byte count overflow");
        return BS_AUDIO_PLAY_ERR_RANGE;
    }
    size_t byte_count = sample_count * sizeof(float);
    if (byte_count > (size_t)ctx->buffer_bytes) {
        bs_ap_set_error("Buffer byte count exceeds allocated AudioQueue buffer");
        return BS_AUDIO_PLAY_ERR_RANGE;
    }

    size_t slot = BS_AP_NUM_BUFFERS;
    for (size_t i = 0u; i < BS_AP_NUM_BUFFERS; i++) {
        if (atomic_load_explicit(&ctx->buf_in_flight[i], memory_order_acquire) == 0) {
            slot = i;
            break;
        }
    }
    if (slot == BS_AP_NUM_BUFFERS) {
        bs_ap_set_error("No free output queue buffers available");
        return BS_AUDIO_PLAY_ERR_STATE;
    }

    AudioQueueBufferRef buf = ctx->buffers[slot];
    if (buf == NULL || buf->mAudioData == NULL || (size_t)buf->mAudioDataBytesCapacity < byte_count) {
        bs_ap_set_error("Output queue buffer is unallocated or undersized");
        return BS_AUDIO_PLAY_ERR_STATE;
    }

    memcpy(buf->mAudioData, samples, byte_count);
    buf->mAudioDataByteSize = (UInt32)byte_count;

    atomic_store_explicit(&ctx->buf_in_flight[slot], 1, memory_order_release);
    atomic_fetch_add_explicit(&ctx->queued_count, 1, memory_order_acq_rel);

    OSStatus st = AudioQueueEnqueueBuffer(ctx->queue, buf, 0u, NULL);
    if (st != noErr) {
        int prev = atomic_exchange_explicit(&ctx->buf_in_flight[slot], 0, memory_order_release);
        if (prev != 0) {
            int cur = atomic_fetch_sub_explicit(&ctx->queued_count, 1, memory_order_acq_rel);
            if (cur <= 0) {
                atomic_store_explicit(&ctx->queued_count, 0, memory_order_release);
            }
        }
        bs_ap_set_error("AudioQueueEnqueueBuffer failed: %d", (int)st);
        return BS_AUDIO_PLAY_ERR_OS;
    }
    return BS_AUDIO_PLAY_OK;
}

int32_t bs_audio_play_open(
    uint32_t device_id,
    double sample_rate,
    uint32_t channels,
    uint32_t buffer_frames,
    uint64_t *out_handle) {
    bs_ap_clear_error();
    if (out_handle == NULL) {
        bs_ap_set_error("NULL out_handle in bs_audio_play_open");
        return BS_AUDIO_PLAY_ERR_INVALID;
    }
    *out_handle = 0u;

    if (!isfinite(sample_rate) || sample_rate < BS_AP_MIN_SAMPLE_RATE || sample_rate > BS_AP_MAX_SAMPLE_RATE) {
        bs_ap_set_error("Invalid sample rate: %.2f", sample_rate);
        return BS_AUDIO_PLAY_ERR_RANGE;
    }
    if (channels < BS_AP_MIN_CHANNELS || channels > BS_AP_MAX_CHANNELS) {
        bs_ap_set_error("Invalid channel count: %u", (unsigned)channels);
        return BS_AUDIO_PLAY_ERR_RANGE;
    }
    if (buffer_frames < BS_AP_MIN_BUF_FRAMES || buffer_frames > BS_AP_MAX_BUF_FRAMES) {
        bs_ap_set_error("Invalid buffer_frames: %u", (unsigned)buffer_frames);
        return BS_AUDIO_PLAY_ERR_RANGE;
    }

    uint64_t bytes_per_frame = (uint64_t)channels * (uint64_t)sizeof(float);
    uint64_t buf_bytes64 = (uint64_t)buffer_frames * bytes_per_frame;
    if (buf_bytes64 == 0u || buf_bytes64 > (uint64_t)BS_AP_MAX_BUFFER_BYTES || buf_bytes64 > (uint64_t)UINT32_MAX) {
        bs_ap_set_error("Output queue buffer size out of bounds");
        return BS_AUDIO_PLAY_ERR_RANGE;
    }
    UInt32 buf_bytes = (UInt32)buf_bytes64;

    BmAudioPlayQueue *ctx = (BmAudioPlayQueue *)calloc(1u, sizeof(BmAudioPlayQueue));
    if (ctx == NULL) {
        bs_ap_set_error("Out of memory allocating output queue context");
        return BS_AUDIO_PLAY_ERR_NO_MEM;
    }
    ctx->channels = channels;
    ctx->buffer_frames = buffer_frames;
    ctx->buffer_bytes = (uint32_t)buf_bytes;
    ctx->sample_rate = sample_rate;
    ctx->gain = 0.0f;
    atomic_init(&ctx->queued_count, 0);
    for (size_t i = 0u; i < BS_AP_NUM_BUFFERS; i++) {
        atomic_init(&ctx->buf_in_flight[i], 0);
    }

    AudioStreamBasicDescription asbd;
    memset(&asbd, 0, sizeof(asbd));
    asbd.mSampleRate = sample_rate;
    asbd.mFormatID = kAudioFormatLinearPCM;
    asbd.mFormatFlags = kLinearPCMFormatFlagIsFloat | kLinearPCMFormatFlagIsPacked;
    asbd.mBitsPerChannel = 32u;
    asbd.mChannelsPerFrame = channels;
    asbd.mBytesPerFrame = (UInt32)bytes_per_frame;
    asbd.mFramesPerPacket = 1u;
    asbd.mBytesPerPacket = asbd.mBytesPerFrame;

    OSStatus st = AudioQueueNewOutput(&asbd, bs_ap_output_callback, ctx, NULL, NULL, 0u, &ctx->queue);
    if (st != noErr || ctx->queue == NULL) {
        bs_ap_set_error("AudioQueueNewOutput failed: %d", (int)st);
        bs_ap_destroy_queue(ctx);
        return BS_AUDIO_PLAY_ERR_OS;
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
            bs_ap_set_error("Failed to query device UID for %u: %d", (unsigned)device_id, (int)st);
            bs_ap_destroy_queue(ctx);
            return BS_AUDIO_PLAY_ERR_OS;
        }
        st = AudioQueueSetProperty(ctx->queue, kAudioQueueProperty_CurrentDevice, &uid, (UInt32)sizeof(uid));
        CFRelease(uid);
        if (st != noErr) {
            bs_ap_set_error("AudioQueueSetProperty(CurrentDevice) failed: %d", (int)st);
            bs_ap_destroy_queue(ctx);
            return BS_AUDIO_PLAY_ERR_OS;
        }
    }

    /* Default to muted so callers explicitly opt into audible gain. */
    st = AudioQueueSetParameter(ctx->queue, kAudioQueueParam_Volume, 0.0f);
    if (st != noErr) {
        bs_ap_set_error("AudioQueueSetParameter(Volume) failed: %d", (int)st);
        bs_ap_destroy_queue(ctx);
        return BS_AUDIO_PLAY_ERR_OS;
    }

    for (size_t i = 0u; i < BS_AP_NUM_BUFFERS; i++) {
        st = AudioQueueAllocateBuffer(ctx->queue, buf_bytes, &ctx->buffers[i]);
        if (st != noErr || ctx->buffers[i] == NULL) {
            bs_ap_set_error("AudioQueueAllocateBuffer failed: %d", (int)st);
            bs_ap_destroy_queue(ctx);
            return BS_AUDIO_PLAY_ERR_OS;
        }
    }

    uint64_t handle = bs_ap_insert_handle(ctx);
    if (handle == 0u) {
        bs_ap_set_error("Maximum open output queue handles reached");
        bs_ap_destroy_queue(ctx);
        return BS_AUDIO_PLAY_ERR_STATE;
    }
    *out_handle = handle;
    return BS_AUDIO_PLAY_OK;
}

int32_t bs_audio_play_set_gain(uint64_t handle, float gain) {
    bs_ap_clear_error();
    if (!isfinite(gain) || gain < BS_AP_MIN_GAIN || gain > BS_AP_MAX_GAIN) {
        bs_ap_set_error("Invalid gain %.4f (expected [0.0, 2.0])", (double)gain);
        return BS_AUDIO_PLAY_ERR_RANGE;
    }
    pthread_mutex_lock(&g_play_lock);
    BmAudioPlayQueue *ctx = bs_ap_lookup_locked(handle);
    if (ctx == NULL || ctx->queue == NULL) {
        pthread_mutex_unlock(&g_play_lock);
        bs_ap_set_error("Invalid output queue handle");
        return BS_AUDIO_PLAY_ERR_INVALID;
    }
    OSStatus st = AudioQueueSetParameter(ctx->queue, kAudioQueueParam_Volume, gain);
    if (st != noErr) {
        pthread_mutex_unlock(&g_play_lock);
        bs_ap_set_error("AudioQueueSetParameter(Volume) failed: %d", (int)st);
        return BS_AUDIO_PLAY_ERR_OS;
    }
    ctx->gain = gain;
    pthread_mutex_unlock(&g_play_lock);
    return BS_AUDIO_PLAY_OK;
}

int32_t bs_audio_play_enqueue_f32(uint64_t handle, const float *samples, size_t frame_count) {
    bs_ap_clear_error();
    pthread_mutex_lock(&g_play_lock);
    BmAudioPlayQueue *ctx = bs_ap_lookup_locked(handle);
    int32_t rc = bs_ap_enqueue_locked(ctx, samples, frame_count);
    pthread_mutex_unlock(&g_play_lock);
    return rc;
}

int32_t bs_audio_play_enqueue_f32_samples(uint64_t handle, const float *samples, size_t sample_count) {
    bs_ap_clear_error();
    if (samples == NULL) {
        bs_ap_set_error("NULL samples pointer in bs_audio_play_enqueue_f32_samples");
        return BS_AUDIO_PLAY_ERR_INVALID;
    }
    pthread_mutex_lock(&g_play_lock);
    BmAudioPlayQueue *ctx = bs_ap_lookup_locked(handle);
    if (ctx == NULL || ctx->channels == 0u) {
        pthread_mutex_unlock(&g_play_lock);
        bs_ap_set_error("Invalid output queue handle");
        return BS_AUDIO_PLAY_ERR_INVALID;
    }
    size_t ch = (size_t)ctx->channels;
    if (sample_count == 0u || (sample_count % ch) != 0u) {
        pthread_mutex_unlock(&g_play_lock);
        bs_ap_set_error("sample_count %zu must be a positive multiple of channels %zu", sample_count, ch);
        return BS_AUDIO_PLAY_ERR_RANGE;
    }
    int32_t rc = bs_ap_enqueue_locked(ctx, samples, sample_count / ch);
    pthread_mutex_unlock(&g_play_lock);
    return rc;
}

int32_t bs_audio_play_queued_buffers(uint64_t handle) {
    pthread_mutex_lock(&g_play_lock);
    BmAudioPlayQueue *ctx = bs_ap_lookup_locked(handle);
    if (ctx == NULL) {
        pthread_mutex_unlock(&g_play_lock);
        return 0;
    }
    int count = atomic_load_explicit(&ctx->queued_count, memory_order_acquire);
    pthread_mutex_unlock(&g_play_lock);
    return count < 0 ? 0 : (int32_t)count;
}

int32_t bs_audio_play_stop(uint64_t handle) {
    bs_ap_clear_error();
    pthread_mutex_lock(&g_play_lock);
    BmAudioPlayQueue *ctx = bs_ap_lookup_locked(handle);
    if (ctx == NULL || ctx->queue == NULL) {
        pthread_mutex_unlock(&g_play_lock);
        bs_ap_set_error("Invalid output queue handle");
        return BS_AUDIO_PLAY_ERR_INVALID;
    }
    OSStatus st = AudioQueueStop(ctx->queue, true);
    for (size_t i = 0u; i < BS_AP_NUM_BUFFERS; i++) {
        atomic_store_explicit(&ctx->buf_in_flight[i], 0, memory_order_release);
    }
    atomic_store_explicit(&ctx->queued_count, 0, memory_order_release);
    pthread_mutex_unlock(&g_play_lock);
    if (st != noErr) {
        bs_ap_set_error("AudioQueueStop failed: %d", (int)st);
        return BS_AUDIO_PLAY_ERR_OS;
    }
    return BS_AUDIO_PLAY_OK;
}

int32_t bs_audio_play_close(uint64_t handle) {
    bs_ap_clear_error();
    BmAudioPlayQueue *ctx = bs_ap_remove_handle(handle);
    if (ctx == NULL) {
        return BS_AUDIO_PLAY_ERR_INVALID;
    }
    bs_ap_destroy_queue(ctx);
    return BS_AUDIO_PLAY_OK;
}

#else

int32_t bs_audio_play_open(
    uint32_t device_id,
    double sample_rate,
    uint32_t channels,
    uint32_t buffer_frames,
    uint64_t *out_handle) {
    (void)device_id;
    (void)sample_rate;
    (void)channels;
    (void)buffer_frames;
    if (out_handle != NULL) {
        *out_handle = 0u;
    }
    bs_ap_set_error("AudioToolbox output unavailable on this platform");
    return BS_AUDIO_PLAY_ERR_UNSUPPORTED;
}

int32_t bs_audio_play_set_gain(uint64_t handle, float gain) {
    (void)handle;
    (void)gain;
    bs_ap_set_error("AudioToolbox output unavailable on this platform");
    return BS_AUDIO_PLAY_ERR_UNSUPPORTED;
}

int32_t bs_audio_play_enqueue_f32(uint64_t handle, const float *samples, size_t frame_count) {
    (void)handle;
    (void)samples;
    (void)frame_count;
    bs_ap_set_error("AudioToolbox output unavailable on this platform");
    return BS_AUDIO_PLAY_ERR_UNSUPPORTED;
}

int32_t bs_audio_play_enqueue_f32_samples(uint64_t handle, const float *samples, size_t sample_count) {
    (void)handle;
    (void)samples;
    (void)sample_count;
    bs_ap_set_error("AudioToolbox output unavailable on this platform");
    return BS_AUDIO_PLAY_ERR_UNSUPPORTED;
}

int32_t bs_audio_play_queued_buffers(uint64_t handle) {
    (void)handle;
    return 0;
}

int32_t bs_audio_play_stop(uint64_t handle) {
    (void)handle;
    bs_ap_set_error("AudioToolbox output unavailable on this platform");
    return BS_AUDIO_PLAY_ERR_UNSUPPORTED;
}

int32_t bs_audio_play_close(uint64_t handle) {
    (void)handle;
    bs_ap_set_error("AudioToolbox output unavailable on this platform");
    return BS_AUDIO_PLAY_ERR_UNSUPPORTED;
}

#endif
