// SPDX-License-Identifier: GPL-3.0-or-later
// Adapted in part from PokeMMO-Prospero (GPL-3.0-or-later), loader/platform/ps5/platform_ps5.c
// (sceAudioOut open/close/output pattern) and loader/src/linux_audio_out.c (blocking output thread).
// PS5 SDL3 compatibility shim: audio stream backed by sceAudioOut.
#include <SDL3/SDL.h>
#include <SDL3/SDL_audio.h>

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <thread>
#include <vector>
#include <condition_variable>

#ifdef __PROSPERO__
extern "C" {
int sceAudioOutInit(void);
int sceAudioOutOpen(int user, int type, int index, unsigned frames, unsigned frequency, unsigned format);
int sceAudioOutOutput(int handle, const void *data);
int sceAudioOutClose(int handle);
int sceUserServiceInitialize(void *);
int sceUserServiceGetInitialUser(int *);
}
#endif

namespace {
constexpr size_t kRingBytes = 512 * 1024;
constexpr size_t kBlockBytes = 4096; // 1024 frames * 4 bytes (S16 stereo)
} // namespace

struct SDL_AudioStream {
    std::mutex mtx;
    std::condition_variable cv;
    std::vector<char> ring;
    size_t capacity = kRingBytes;
    size_t head = 0;
    size_t count = 0;
    float gain = 1.0f;
    bool paused = true;
    bool stop = false;
    std::thread worker;
    int handle = -1;
    bool opened = false;
    bool output_failed = false;
};

namespace {
static void close_audio_out(SDL_AudioStream *s) {
#ifdef __PROSPERO__
    if (s->opened && s->handle >= 0) {
        sceAudioOutClose(s->handle);
    }
#endif
    s->handle = -1;
    s->opened = false;
}

static bool open_audio_out(SDL_AudioStream *s) {
#ifdef __PROSPERO__
    sceAudioOutInit();
    int user = -1;
    sceUserServiceInitialize(nullptr);
    sceUserServiceGetInitialUser(&user);
    const int users[2] = {255, user};
    int handle = -1;
    for (int i = 0; i < 2 && handle < 0; i++) {
        handle = sceAudioOutOpen(users[i], 0, 0, 1024, 48000, 1);
        if (handle >= 0) {
            s->handle = handle;
            s->opened = true;
            s->output_failed = false;
            return true;
        }
    }
    s->handle = -1;
    s->opened = false;
    return false;
#else
    (void)s;
    return false;
#endif
}
} // namespace

static void ring_clear(SDL_AudioStream *s) {
    std::lock_guard<std::mutex> lk(s->mtx);
    s->head = 0;
    s->count = 0;
    s->cv.notify_all();
}

static void ring_put(SDL_AudioStream *s, const void *buf, int len) {
    if (len <= 0 || !buf) return;
    std::lock_guard<std::mutex> lk(s->mtx);
    const char *src = static_cast<const char *>(buf);
    size_t n = static_cast<size_t>(len);
    if (n >= s->capacity) {
        // keep only the tail
        s->count = 0;
        s->head = 0;
        size_t keep = s->capacity;
        size_t off = n - keep;
        // append last `keep` bytes
        for (size_t i = 0; i < keep; i++) {
            s->ring[(s->head + s->count) % s->capacity] = src[off + i];
            s->count++;
        }
        s->cv.notify_all();
        return;
    }
    // make room by dropping oldest
    if (n > s->capacity - s->count) {
        size_t drop = n - (s->capacity - s->count);
        s->head = (s->head + drop) % s->capacity;
        s->count -= drop;
    }
    // append
    for (size_t i = 0; i < n; i++) {
        s->ring[(s->head + s->count) % s->capacity] = src[i];
        s->count++;
    }
    s->cv.notify_all();
}

static size_t ring_take(SDL_AudioStream *s, char *dst, size_t want) {
    size_t got = 0;
    std::lock_guard<std::mutex> lk(s->mtx);
    size_t n = (want < s->count) ? want : s->count;
    for (size_t i = 0; i < n; i++) {
        dst[i] = s->ring[(s->head + i) % s->capacity];
    }
    s->head = (s->head + n) % s->capacity;
    s->count -= n;
    got = n;
    return got;
}

static void worker_main(SDL_AudioStream *s) {
    char block[kBlockBytes];
    auto last_tick = std::chrono::steady_clock::now();
    auto next_open_try = last_tick;
    bool open_fail_logged = false;
    while (true) {
        auto now = std::chrono::steady_clock::now();
        auto gap = std::chrono::duration_cast<std::chrono::milliseconds>(now - last_tick);
        last_tick = now;
        if (gap.count() > 500) {
            ring_clear(s);
            if (s->opened) {
                close_audio_out(s);
                if (open_audio_out(s)) {
                    std::fprintf(stderr, "sdl3_shim: resumed after a long gap; audio handle reopened\n");
                    open_fail_logged = false;
                } else {
                    std::fprintf(stderr, "sdl3_shim: resumed after a long gap; reopen failed, will retry\n");
                    s->output_failed = true;
                    open_fail_logged = true;
                    next_open_try = std::chrono::steady_clock::now() + std::chrono::seconds(1);
                }
            }
        }

        {
            std::unique_lock<std::mutex> lk(s->mtx);
            s->cv.wait_for(lk, std::chrono::milliseconds(10),
                           [&] { return s->stop || !s->paused; });
            if (s->stop) break;
            if (s->paused) continue;
        }

        if (!s->opened || s->output_failed) {
            now = std::chrono::steady_clock::now();
            if (now >= next_open_try) {
                if (s->output_failed) {
                    close_audio_out(s);
                }
                if (open_audio_out(s)) {
                    ring_clear(s);
                    s->output_failed = false;
                    if (open_fail_logged) {
                        std::fprintf(stderr, "sdl3_shim: audio output recovered\n");
                        open_fail_logged = false;
                    }
                } else {
                    if (!open_fail_logged) {
                        std::fprintf(stderr, "sdl3_shim: sceAudioOutOpen failed; will retry\n");
                        open_fail_logged = true;
                    }
                    next_open_try = std::chrono::steady_clock::now() + std::chrono::seconds(1);
                }
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
            last_tick = std::chrono::steady_clock::now();
            continue;
        }

        size_t got = ring_take(s, block, kBlockBytes);
        if (got < kBlockBytes) {
            std::memset(block + got, 0, kBlockBytes - got);
        }
        // apply gain to the real (non-silence) portion
        if (got > 0) {
            size_t samples = got / 2;
            int16_t *p = reinterpret_cast<int16_t *>(block);
            float g;
            {
                std::lock_guard<std::mutex> lk(s->mtx);
                g = s->gain;
            }
            for (size_t i = 0; i < samples; i++) {
                float v = static_cast<float>(p[i]) * g;
                if (v > 32767.0f) v = 32767.0f;
                if (v < -32768.0f) v = -32768.0f;
                p[i] = static_cast<int16_t>(v);
            }
        }
#ifdef __PROSPERO__
        int rc = sceAudioOutOutput(s->handle, block);
        if (rc < 0) {
            if (!s->output_failed) {
                std::fprintf(stderr, "sdl3_shim: sceAudioOutOutput failed (0x%x); closing audio output\n",
                             static_cast<unsigned>(rc));
            }
            close_audio_out(s);
            s->output_failed = true;
            next_open_try = std::chrono::steady_clock::now() + std::chrono::seconds(1);
            open_fail_logged = true;
        }
#else
        (void)block;
        std::this_thread::sleep_for(std::chrono::milliseconds(21));
#endif
        last_tick = std::chrono::steady_clock::now();
    }
}

extern "C" {

SDL_AudioStream *SDL_OpenAudioDeviceStream(SDL_AudioDeviceID devid, const SDL_AudioSpec *spec,
                                          SDL_AudioStreamCallback callback, void *userdata) {
    (void)devid;
    (void)callback;
    (void)userdata;
    if (!spec || spec->format != SDL_AUDIO_S16 || spec->channels != 2 || spec->freq != 48000) {
        std::fprintf(stderr, "sdl3_shim: unsupported audio spec (fmt=%u ch=%d freq=%d)\n",
                     spec ? static_cast<unsigned>(spec->format) : 0u,
                     spec ? spec->channels : 0, spec ? spec->freq : 0);
        return nullptr;
    }

    SDL_AudioStream *s = new (std::nothrow) SDL_AudioStream();
    if (!s) return nullptr;
    s->ring.assign(kRingBytes, 0);

    if (!open_audio_out(s)) {
#ifdef __PROSPERO__
        std::fprintf(stderr, "sdl3_shim: sceAudioOutOpen failed (will retry in background)\n");
#endif
    }

    s->worker = std::thread(worker_main, s);
    return s;
}

bool SDL_PutAudioStreamData(SDL_AudioStream *stream, const void *buf, int len) {
    if (!stream) return false;
    ring_put(stream, buf, len);
    return true;
}

int SDL_GetAudioStreamQueued(SDL_AudioStream *stream) {
    if (!stream) return 0;
    std::lock_guard<std::mutex> lk(stream->mtx);
    return static_cast<int>(stream->count);
}

bool SDL_ClearAudioStream(SDL_AudioStream *stream) {
    if (!stream) return false;
    std::lock_guard<std::mutex> lk(stream->mtx);
    stream->head = 0;
    stream->count = 0;
    stream->cv.notify_all();
    return true;
}

float SDL_GetAudioStreamGain(SDL_AudioStream *stream) {
    if (!stream) return -1.0f;
    std::lock_guard<std::mutex> lk(stream->mtx);
    return stream->gain;
}

bool SDL_SetAudioStreamGain(SDL_AudioStream *stream, float gain) {
    if (!stream) return false;
    std::lock_guard<std::mutex> lk(stream->mtx);
    if (gain < 0.0f) gain = 0.0f;
    stream->gain = gain;
    return true;
}

bool SDL_PauseAudioStreamDevice(SDL_AudioStream *stream) {
    if (!stream) return false;
    std::lock_guard<std::mutex> lk(stream->mtx);
    stream->paused = true;
    stream->head = 0;
    stream->count = 0;
    stream->cv.notify_all();
    return true;
}

bool SDL_ResumeAudioStreamDevice(SDL_AudioStream *stream) {
    if (!stream) return false;
    std::lock_guard<std::mutex> lk(stream->mtx);
    stream->paused = false;
    stream->cv.notify_all();
    return true;
}

bool SDL_AudioStreamDevicePaused(SDL_AudioStream *stream) {
    if (!stream) return false;
    std::lock_guard<std::mutex> lk(stream->mtx);
    return stream->paused;
}

void SDL_DestroyAudioStream(SDL_AudioStream *stream) {
    if (!stream) return;
    {
        std::lock_guard<std::mutex> lk(stream->mtx);
        stream->stop = true;
        stream->cv.notify_all();
    }
    if (stream->worker.joinable()) stream->worker.join();
#ifdef __PROSPERO__
    close_audio_out(stream);
#endif
    delete stream;
}

} // extern "C"
