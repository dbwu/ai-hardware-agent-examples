#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <mmsystem.h>
#include "ws_win_media.h"
#include "ai_audio.h"
#include "ai_playback.h"
#include "ws63_config.h"
#include <stdatomic.h>
#include <string.h>

enum {
    SAMPLE_RATE = 8000, CAPTURE_CHUNK = 160, CAPTURE_BUFFERS = 16,
    CAPTURE_CAPACITY = 30 * SAMPLE_RATE,
    OUTPUT_CHUNK = 320, OUTPUT_BUFFERS = 3
};
static CRITICAL_SECTION input_lock, output_lock;
static int input_error, output_error;
static atomic_uint_least32_t requested_press;
static const WAVEFORMATEX format = {
    .wFormatTag = WAVE_FORMAT_PCM, .nChannels = 1, .nSamplesPerSec = SAMPLE_RATE,
    .nAvgBytesPerSec = SAMPLE_RATE * sizeof(int16_t),
    .nBlockAlign = sizeof(int16_t), .wBitsPerSample = 16
};

static struct {
    HWAVEIN handle;
    WAVEHDR headers[CAPTURE_BUFFERS];
    int16_t pcm[CAPTURE_BUFFERS][CAPTURE_CHUNK];
    int16_t samples[CAPTURE_CAPACITY];
    unsigned next;
    size_t read, size;
    uint64_t seen;
    uint32_t round, press;
    bool running;
} capture;

static struct {
    HWAVEOUT handle;
    WAVEHDR headers[OUTPUT_BUFFERS];
    int16_t pcm[OUTPUT_BUFFERS][OUTPUT_CHUNK];
    ai_playback_t queue;
    uint8_t storage[WS_AI_PLAYBACK_BYTES];
    uint32_t round;
    bool drained;
} output;

static DWORD flags(const WAVEHDR *header) {
    return *(const volatile DWORD *)&header->dwFlags;
}

static int close_input(bool reset) {
    capture.running = false;
    if (!capture.handle) return 0;
    int rc = reset && waveInReset(capture.handle) ? -5 : 0;
    for (size_t i = 0; i < CAPTURE_BUFFERS; ++i) {
        WAVEHDR *header = &capture.headers[i];
        if ((flags(header) & WHDR_PREPARED) &&
            waveInUnprepareHeader(capture.handle, header, sizeof(*header))) rc = -5;
    }
    if (waveInClose(capture.handle)) rc = -5;
    else capture.handle = NULL;
    return rc;
}

static int collect(bool recycle, uint64_t upper) {
    for (unsigned i = 0; i < CAPTURE_BUFFERS; ++i) {
        WAVEHDR *header = &capture.headers[capture.next];
        if (!(flags(header) & WHDR_DONE)) break;
        if (header->dwBytesRecorded > header->dwBufferLength ||
            header->dwBytesRecorded % sizeof(int16_t)) return -5;
        size_t count = header->dwBytesRecorded / sizeof(int16_t);
        uint64_t valid = upper > capture.seen ? upper - capture.seen : 0;
        size_t keep = valid < count ? (size_t)valid : count;
        if (keep > CAPTURE_CAPACITY - capture.size) return -5;
        size_t write = (capture.read + capture.size) % CAPTURE_CAPACITY;
        for (size_t j = 0; j < keep; ++j)
            capture.samples[(write + j) % CAPTURE_CAPACITY] = capture.pcm[capture.next][j];
        capture.size += keep;
        capture.seen += count;
        capture.next = (capture.next + 1) % CAPTURE_BUFFERS;
        if (recycle) {
            header->dwBytesRecorded = 0;
            if (waveInAddBuffer(capture.handle, header, sizeof(*header))) return -5;
        }
    }
    return 0;
}

void ws_capture_press(uint32_t press) {
    atomic_store(&requested_press, press);
}

int ws_capture_begin(uint32_t round, uint32_t press) {
    EnterCriticalSection(&input_lock);
    int rc = -5;
    if (input_error || capture.handle) goto done;
    capture.round = round;
    capture.press = press;
    capture.next = capture.read = capture.size = 0;
    capture.seen = 0;
    if (press && atomic_load(&requested_press) != press) {
        rc = 0;
        goto done; /* The entire press ended before the owner could start it. */
    }
    if (waveInOpen(&capture.handle, WAVE_MAPPER, &format, 0, 0, CALLBACK_NULL)) goto done;
    for (size_t i = 0; i < CAPTURE_BUFFERS; ++i) {
        WAVEHDR *header = &capture.headers[i];
        *header = (WAVEHDR){.lpData = (LPSTR)capture.pcm[i], .dwBufferLength = sizeof(capture.pcm[i])};
        if (waveInPrepareHeader(capture.handle, header, sizeof(*header)) ||
            waveInAddBuffer(capture.handle, header, sizeof(*header))) goto failed;
    }
    if (press && atomic_load(&requested_press) != press) {
        rc = close_input(true);
        goto done;
    }
    if (waveInStart(capture.handle)) goto failed;
    capture.running = true;
    rc = 0;
    goto done;
failed:
    if (close_input(true)) input_error = -5;
done:
    LeaveCriticalSection(&input_lock);
    return rc;
}

static bool capture_position(uint64_t *samples) {
    MMTIME position = {.wType = TIME_SAMPLES};
    if (waveInGetPosition(capture.handle, &position, sizeof(position)) ||
        (position.wType != TIME_SAMPLES && position.wType != TIME_BYTES)) {
        position.wType = TIME_BYTES;
        if (waveInGetPosition(capture.handle, &position, sizeof(position))) return false;
    }
    if (position.wType == TIME_SAMPLES) *samples = position.u.sample;
    else if (position.wType == TIME_BYTES && position.u.cb % format.nBlockAlign == 0)
        *samples = position.u.cb / format.nBlockAlign;
    else return false;
    return true;
}

static int stop_and_collect(void) {
    uint64_t upper;
    /* Snapshot the running device at release. On return from Stop or Reset
     * a header can contain more samples than were valid at that boundary. */
    bool exact = capture_position(&upper);
    if (waveInStop(capture.handle) || !exact) return -5;
    if (capture.seen > upper) {
        /* Manual input has not been uploaded yet. Trim any staged excess. */
        capture.size = (size_t)upper;
    }
    if (waveInReset(capture.handle)) return -5;
    int rc = collect(false, upper);
    return rc || capture.seen < upper ? -5 : 0;
}

static int seal(void) {
    int rc = stop_and_collect();
    if (close_input(rc != 0)) rc = -5;
    if (rc) capture.size = 0;
    return rc;
}

void ws_capture_signal(uint32_t press, bool cancel) {
    uint_least32_t expected = press;
    if (!press || !atomic_compare_exchange_strong(&requested_press, &expected, 0)) return;
    EnterCriticalSection(&input_lock);
    if (capture.running && capture.press == press) {
        if (cancel) {
            capture.size = 0;
            input_error = close_input(true);
        } else input_error = seal();
    }
    LeaveCriticalSection(&input_lock);
}

int ws_capture_end(uint32_t round) {
    EnterCriticalSection(&input_lock);
    int rc = capture.running || capture.round != round ? -5 : input_error;
    LeaveCriticalSection(&input_lock);
    return rc;
}

int ws_capture_discard(void) {
    EnterCriticalSection(&input_lock);
    capture.size = 0;
    int rc = close_input(true);
    LeaveCriticalSection(&input_lock);
    return rc;
}

bool ws_capture_running(uint32_t round) {
    EnterCriticalSection(&input_lock);
    bool running = capture.round == round && capture.running;
    LeaveCriticalSection(&input_lock);
    return running;
}

int ws_capture_read(uint32_t round, uint8_t *audio, size_t capacity) {
    int16_t pcm[CAPTURE_CHUNK];
    EnterCriticalSection(&input_lock);
    if (capture.round != round || !capture.size) {
        LeaveCriticalSection(&input_lock);
        return 0;
    }
    size_t count = capture.size;
    if (count > CAPTURE_CHUNK) count = CAPTURE_CHUNK;
    if (count > capacity / 2) count = capacity / 2;
    for (size_t i = 0; i < count; ++i)
        pcm[i] = capture.samples[(capture.read + i) % CAPTURE_CAPACITY];
    capture.read = (capture.read + count) % CAPTURE_CAPACITY;
    capture.size -= count;
    LeaveCriticalSection(&input_lock);
    return ai_audio_encode_slots(pcm, count, 1, 0, AI_AUDIO_NO_REFERENCE, audio, capacity);
}

static int close_output(bool reset) {
    if (!output.handle) return 0;
    int rc = reset && waveOutReset(output.handle) ? -6 : 0;
    for (size_t i = 0; i < OUTPUT_BUFFERS; ++i) {
        WAVEHDR *header = &output.headers[i];
        if ((flags(header) & WHDR_PREPARED) &&
            waveOutUnprepareHeader(output.handle, header, sizeof(*header))) rc = -6;
    }
    if (waveOutClose(output.handle)) rc = -6;
    else output.handle = NULL;
    return rc;
}

int ws_output_reset(uint32_t round) {
    EnterCriticalSection(&output_lock);
    ai_playback_reset(&output.queue);
    output.round = round;
    output.drained = false;
    int rc = close_output(true);
    if (rc) output_error = rc;
    LeaveCriticalSection(&output_lock);
    return rc;
}

int ws_output_push(uint32_t round, const uint8_t *audio, size_t size) {
    EnterCriticalSection(&output_lock);
    int rc = 0;
    if (output.round == round) {
        rc = ai_playback_push(&output.queue, audio, size);
        /* A late frame can reopen the device. Keep the finish hint so a
         * short tail bypasses prebuffering and can drain on its own. */
        if (!rc && size) output.drained = false;
    }
    LeaveCriticalSection(&output_lock);
    return rc;
}

void ws_output_finish(uint32_t round) {
    EnterCriticalSection(&output_lock);
    if (output.round == round && !output.drained) ai_playback_finish(&output.queue);
    LeaveCriticalSection(&output_lock);
}

bool ws_output_drained(uint32_t round) {
    EnterCriticalSection(&output_lock);
    bool drained = output.round == round && output.drained;
    LeaveCriticalSection(&output_lock);
    return drained;
}

bool ws_output_running(uint32_t round) {
    EnterCriticalSection(&output_lock);
    bool running = false;
    if (output.round == round && output.handle && !output_error) {
        for (size_t i = 0; i < OUTPUT_BUFFERS; ++i) {
            if (flags(&output.headers[i]) & WHDR_INQUEUE) {
                running = true;
                break;
            }
        }
    }
    LeaveCriticalSection(&output_lock);
    return running;
}

static int play(void) {
    bool pending = false;
    for (size_t i = 0; i < OUTPUT_BUFFERS; ++i) {
        WAVEHDR *header = &output.headers[i];
        if (flags(header) & WHDR_INQUEUE) {
            pending = true;
            continue;
        }
        uint8_t encoded[OUTPUT_CHUNK];
        size_t count = ai_playback_pull(&output.queue, encoded, sizeof(encoded));
        if (!count) continue;
        if (!output.handle) {
            memset(output.headers, 0, sizeof(output.headers));
            if (waveOutOpen(&output.handle, WAVE_MAPPER, &format, 0, 0, CALLBACK_NULL)) return -6;
        }
        if (!(flags(header) & WHDR_PREPARED)) {
            header->lpData = (LPSTR)output.pcm[i];
            header->dwBufferLength = sizeof(output.pcm[i]);
            if (waveOutPrepareHeader(output.handle, header, sizeof(*header))) return -6;
        }
        for (size_t j = 0; j < count; ++j) output.pcm[i][j] = ai_alaw_decode(encoded[j]);
        header->dwBufferLength = (DWORD)(count * sizeof(int16_t));
        if (waveOutWrite(output.handle, header, sizeof(*header))) return -6;
        pending = true;
    }
    if (output.queue.finished && !output.queue.size && !pending && !output.drained) {
        if (close_output(false)) return -6;
        output.drained = true;
    }
    return 0;
}

int ws_win_media_init(void) {
    InitializeCriticalSection(&input_lock);
    InitializeCriticalSection(&output_lock);
    return ai_playback_init(&output.queue, output.storage, sizeof(output.storage), 1600);
}

void ws_win_media_service(void) {
    EnterCriticalSection(&input_lock);
    if (!input_error && capture.running) {
        input_error = collect(true, UINT64_MAX);
        if (input_error) close_input(true);
    }
    LeaveCriticalSection(&input_lock);
    EnterCriticalSection(&output_lock);
    if (!output_error) output_error = play();
    LeaveCriticalSection(&output_lock);
}

int ws_win_media_error(void) {
    EnterCriticalSection(&input_lock);
    int rc = input_error;
    LeaveCriticalSection(&input_lock);
    if (rc) return rc;
    EnterCriticalSection(&output_lock);
    rc = output_error;
    LeaveCriticalSection(&output_lock);
    return rc;
}

void ws_win_media_clear_error(void) {
    EnterCriticalSection(&input_lock);
    if (!capture.handle) input_error = 0;
    LeaveCriticalSection(&input_lock);
    EnterCriticalSection(&output_lock);
    if (!output.handle) output_error = 0;
    LeaveCriticalSection(&output_lock);
}