#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <mmsystem.h>
#include "ai_audio.h"
#include "ai_cloud.h"
#include "ai_screen.h"
#include "convai_api.h"
#include "ws_dialog_cloud.h"
#include "ws_dialog_view.h"
#include "ws_win_media.h"
#include <assert.h>
#include <stdlib.h>
#include <string.h>

/* Buffers move only as the test advances the fake device and delivers SDK
 * callbacks. The session-update test additionally links the SDK encoder. */
static WAVEHDR *input_queue[16], *output_queue[3];
static unsigned input_count, output_count, opens, writes, played_resets, stopped;
static bool recording, input_open, output_open;
static DWORD samples;
static DWORD release_position = UINT32_MAX;
static bool position_in_bytes;
static unsigned start_samples;
static unsigned tail_count;
static int16_t tail;
static uint64_t now_us = 1000000;
static uint32_t now_ms;
static HWAVEIN input_handle = (HWAVEIN)(uintptr_t)1;
static HWAVEOUT output_handle = (HWAVEOUT)(uintptr_t)2;

uint64_t ws_media_now_us(void) { return now_us; }

static void format_ok(const WAVEFORMATEX *format, DWORD_PTR callback, DWORD flags) {
    assert(format->wFormatTag == WAVE_FORMAT_PCM && format->nChannels == 1 &&
           format->nSamplesPerSec == 8000 && format->wBitsPerSample == 16);
    assert(!callback && flags == CALLBACK_NULL);
}
static void prepare_header(WAVEHDR *header, UINT size) {
    assert(size == sizeof(*header) && header->lpData && header->dwBufferLength);
    header->dwFlags |= WHDR_PREPARED;
}
static void unprepare_header(WAVEHDR *header, UINT size) {
    assert(size == sizeof(*header) && (header->dwFlags & WHDR_PREPARED) &&
           !(header->dwFlags & WHDR_INQUEUE));
    header->dwFlags &= ~WHDR_PREPARED;
}
MMRESULT WINAPI waveInOpen(LPHWAVEIN out, UINT device, LPCWAVEFORMATEX format,
                           DWORD_PTR callback, DWORD_PTR instance, DWORD flags) {
    (void)instance;
    assert(!input_open && device == WAVE_MAPPER);
    format_ok(format, callback, flags);
    *out = input_handle;
    input_open = true;
    samples = 0;
    release_position = UINT32_MAX;
    position_in_bytes = false;
    ++opens;
    return MMSYSERR_NOERROR;
}
MMRESULT WINAPI waveInPrepareHeader(HWAVEIN device, LPWAVEHDR header, UINT size) {
    assert(input_open && device == input_handle);
    prepare_header(header, size);
    return MMSYSERR_NOERROR;
}
MMRESULT WINAPI waveInUnprepareHeader(HWAVEIN device, LPWAVEHDR header, UINT size) {
    assert(input_open && device == input_handle);
    unprepare_header(header, size);
    return MMSYSERR_NOERROR;
}
MMRESULT WINAPI waveInAddBuffer(HWAVEIN device, LPWAVEHDR header, UINT size) {
    assert(input_open && device == input_handle && size == sizeof(*header));
    assert((header->dwFlags & WHDR_PREPARED) && input_count < 16);
    header->dwFlags = (header->dwFlags & ~WHDR_DONE) | WHDR_INQUEUE;
    input_queue[input_count++] = header;
    return MMSYSERR_NOERROR;
}
static void captured(unsigned count, int16_t value);
MMRESULT WINAPI waveInStart(HWAVEIN device) {
    assert(input_open && device == input_handle && input_count == 16 && !recording);
    recording = true;
    if (start_samples) {
        captured(start_samples, 1800);
        now_us += 30000;
    }
    return MMSYSERR_NOERROR;
}
static void captured(unsigned count, int16_t value) {
    assert(input_count && recording);
    WAVEHDR *header = input_queue[0];
    assert(count * sizeof(int16_t) <= header->dwBufferLength);
    memmove(&input_queue[0], &input_queue[1], (--input_count) * sizeof(input_queue[0]));
    int16_t *pcm = (int16_t *)header->lpData;
    for (unsigned i = 0; i < count; ++i) pcm[i] = value;
    header->dwBytesRecorded = count * sizeof(int16_t);
    header->dwFlags = (header->dwFlags & ~WHDR_INQUEUE) | WHDR_DONE;
    samples += count;
}
MMRESULT WINAPI waveInStop(HWAVEIN device) {
    assert(device == input_handle && recording);
    if (tail_count) captured(tail_count, tail);
    tail_count = 0;
    recording = false;
    ++stopped;
    return MMSYSERR_NOERROR;
}
MMRESULT WINAPI waveInGetPosition(HWAVEIN device, LPMMTIME position, UINT size) {
    assert(input_open && device == input_handle && size == sizeof(*position));
    assert(position->wType == TIME_SAMPLES);
    DWORD current = release_position == UINT32_MAX ? samples : release_position;
    if (position_in_bytes) {
        position->wType = TIME_BYTES;
        position->u.cb = current * sizeof(int16_t);
    } else position->u.sample = current;
    return MMSYSERR_NOERROR;
}
MMRESULT WINAPI waveInReset(HWAVEIN device) {
    assert(input_open && device == input_handle);
    while (input_count) {
        WAVEHDR *header = input_queue[--input_count];
        header->dwBytesRecorded = 0;
        header->dwFlags = (header->dwFlags & ~WHDR_INQUEUE) | WHDR_DONE;
    }
    recording = false;
    return MMSYSERR_NOERROR;
}
MMRESULT WINAPI waveInClose(HWAVEIN device) {
    assert(input_open && device == input_handle && !input_count && !recording);
    input_open = false;
    return MMSYSERR_NOERROR;
}
MMRESULT WINAPI waveOutOpen(LPHWAVEOUT out, UINT device, LPCWAVEFORMATEX format,
                            DWORD_PTR callback, DWORD_PTR instance, DWORD flags) {
    (void)instance;
    assert(!output_open && device == WAVE_MAPPER);
    format_ok(format, callback, flags);
    *out = output_handle;
    output_open = true;
    return MMSYSERR_NOERROR;
}
MMRESULT WINAPI waveOutPrepareHeader(HWAVEOUT device, LPWAVEHDR header, UINT size) {
    assert(output_open && device == output_handle);
    prepare_header(header, size);
    return MMSYSERR_NOERROR;
}
MMRESULT WINAPI waveOutUnprepareHeader(HWAVEOUT device, LPWAVEHDR header, UINT size) {
    assert(output_open && device == output_handle);
    unprepare_header(header, size);
    return MMSYSERR_NOERROR;
}
MMRESULT WINAPI waveOutWrite(HWAVEOUT device, LPWAVEHDR header, UINT size) {
    assert(output_open && device == output_handle && size == sizeof(*header));
    assert((header->dwFlags & WHDR_PREPARED) && output_count < 3);
    header->dwFlags = (header->dwFlags & ~WHDR_DONE) | WHDR_INQUEUE;
    output_queue[output_count++] = header;
    ++writes;
    return MMSYSERR_NOERROR;
}
static void played(void) {
    while (output_count) {
        WAVEHDR *header = output_queue[--output_count];
        header->dwFlags = (header->dwFlags & ~WHDR_INQUEUE) | WHDR_DONE;
    }
}
MMRESULT WINAPI waveOutReset(HWAVEOUT device) {
    assert(output_open && device == output_handle);
    played();
    ++played_resets;
    return MMSYSERR_NOERROR;
}
MMRESULT WINAPI waveOutClose(HWAVEOUT device) {
    assert(output_open && device == output_handle && !output_count);
    output_open = false;
    return MMSYSERR_NOERROR;
}

typedef struct {
    const convai_event_handler_t *handler;
    void *ctx;
    size_t appended;
    size_t queued;
    bool committed;
    bool response_requested;
} sdk_t;
static sdk_t sdk[4];
static unsigned engines, destroys, updates, interrupts, appends, commit_attempts, commits;
static unsigned append_attempts, response_attempts;
static bool sdk_active, fail_send, fail_commit, fail_response;
enum send_stage { AUDIO_APPEND, AUDIO_COMMIT, RESPONSE_CREATE, SEND_STAGES };
enum { SDK_QUEUE_CAPACITY = 8192, SDK_FRAME_OVERHEAD = 96 };
static bool limit_queue;
static unsigned network_rejections[SEND_STAGES], rejected[SEND_STAGES];
static uint8_t uploaded[32000];
static size_t uploaded_count;
static ai_controller_t controller;
static ai_message_t events[32];
static unsigned count;

static void lifecycle(unsigned id, convai_event_code_e code) {
    convai_event_t event = {.code = code};
    sdk[id].handler->on_convai_event((convai_engine_t)&sdk[id], &event, sdk[id].ctx);
}
static void status(unsigned id, convai_status_e value) {
    sdk[id].handler->on_convai_conversation_status((convai_engine_t)&sdk[id], value, sdk[id].ctx);
}
static void audio(unsigned id, size_t size) {
    uint8_t bytes[3200];
    assert(size <= sizeof(bytes));
    memset(bytes, 0xd5, size);
    sdk[id].handler->on_convai_audio_data((convai_engine_t)&sdk[id], bytes, size, NULL, sdk[id].ctx);
}
int convai_create(convai_engine_t *out, const char *json,
                  const convai_event_handler_t *handler, void *ctx) {
    assert(!sdk_active && engines < 4 && ctx && !strcmp(json, "{}"));
    sdk[engines] = (sdk_t){.handler = handler, .ctx = ctx};
    *out = (convai_engine_t)&sdk[engines++];
    return 0;
}
int convai_start(convai_engine_t handle, const convai_opt_t *opt) {
    assert(handle == (convai_engine_t)&sdk[engines - 1] && !sdk_active && opt->agent_id);
    sdk_active = true;
    return 0;
}
int convai_stop(convai_engine_t handle) {
    assert(sdk_active && handle == (convai_engine_t)&sdk[engines - 1]);
    lifecycle(engines - 1, CONVAI_EV_DISCONNECTED); /* Callback during teardown. */
    sdk_active = false;
    return 0;
}
void convai_destroy(convai_engine_t handle) {
    assert(!sdk_active && handle == (convai_engine_t)&sdk[engines - 1]);
    ++destroys;
}
#ifdef TEST_SDK_SESSION_UPDATE
void check_encoded_session_update(const char *json);
#endif
int convai_update(convai_engine_t handle, const char *json) {
    assert(sdk_active && handle == (convai_engine_t)&sdk[engines - 1]);
#ifdef TEST_SDK_SESSION_UPDATE
    check_encoded_session_update(json);
#else
    assert(!strcmp(json, "{\"audio\":{\"input\":{\"turn_detection\":null}}}"));
#endif
    ++updates;
    return 0;
}
int convai_interrupt(convai_engine_t handle) {
    assert(sdk_active && handle == (convai_engine_t)&sdk[engines - 1]);
    assert(recording && !output_open);
    ++interrupts;
    return 0;
}
static bool enqueue_frame(sdk_t *instance, enum send_stage stage, size_t payload) {
    size_t size = payload + SDK_FRAME_OVERHEAD;
    if (network_rejections[stage] || (limit_queue && size > SDK_QUEUE_CAPACITY - instance->queued)) {
        if (network_rejections[stage]) --network_rejections[stage];
        ++rejected[stage];
        return false;
    }
    if (limit_queue) instance->queued += size;
    return true;
}
int convai_send_audio(convai_engine_t handle, const void *data, size_t size,
                      const convai_audio_frame_info_t *info) {
    assert(sdk_active && handle == (convai_engine_t)&sdk[engines - 1]);
    assert(info->data_type == CONVAI_AUDIO_DATA_TYPE_G711A);
    sdk_t *instance = (sdk_t *)handle;
    assert(!instance->committed);
#ifdef AI_DIALOG_PUSH_TO_TALK
    assert(!input_open);
#endif
    if (fail_send) return -1;
    if (info->commit) {
        assert(info->commit == 1 && !data && !size && uploaded_count && instance->appended && !input_open);
        ++commit_attempts;
        if (fail_commit) return -1;
        if (!enqueue_frame(instance, AUDIO_COMMIT, 0)) return CONVAI_ERR_NETWORK;
        instance->committed = true;
        ++commits;
    } else {
        assert(data && size && uploaded_count + size <= sizeof(uploaded));
        ++append_attempts;
        if (!enqueue_frame(instance, AUDIO_APPEND, (size + 2) / 3 * 4)) return CONVAI_ERR_NETWORK;
        memcpy(uploaded + uploaded_count, data, size);
        uploaded_count += size;
        instance->appended += size;
        ++appends;
    }
    return 0;
}
int convai_send_message(convai_engine_t handle, const void *data, size_t size,
                        const convai_message_info_t *info) {
    static const char request[] = "{\"type\":\"response.create\"}";
    assert(sdk_active && handle == (convai_engine_t)&sdk[engines - 1]);
    assert(data && size == sizeof(request) - 1 && !strcmp(data, request));
    assert(!info || !info->is_binary);
    sdk_t *instance = (sdk_t *)handle;
    assert(instance->committed && !instance->response_requested && !input_open);
    ++response_attempts;
    if (fail_response) return -1;
    if (!enqueue_frame(instance, RESPONSE_CREATE, size)) return CONVAI_ERR_NETWORK;
    instance->response_requested = true;
    return 0;
}
void ws_post_round(const ai_event_t *event, uint32_t round) {
    assert(count < 32);
    events[count++] = (ai_message_t){.kind = AI_MESSAGE_EVENT, .round = round, .data.event = *event};
}
static bool ready(void *ctx) { (void)ctx; return true; }
static int prepare(void *ctx) {
    (void)ctx;
    ai_cloud_config_t config = {.config_json = "{}", .agent_id = "fixture"};
    return ai_cloud_init(&config);
}
static ai_state_t state(void) { return controller.app.view.state; }
static ai_view_t assert_display(const char *expected) {
    ai_view_t view = ws_dialog_view(&controller);
    char text[80];
    ai_screen_status(&view, text, sizeof(text));
    assert(!strcmp(text, expected));
    return view;
}

static void pump_at(uint32_t when) {
    now_ms = when;
    ws_win_media_service();
    ws_dialog_poll(now_ms);
    for (unsigned i = 0; i < count; ++i) ai_controller_receive(&controller, &events[i], now_ms);
    count = 0;
}
static void pump(void) { pump_at(now_ms + 1); }
static void init(void) {
    assert(!ws_win_media_init());
    ai_controller_ops_t ops = {
        .session = {.start = ai_cloud_start, .stop = ai_cloud_stop},
        .time_ready = ready, .prepare = prepare, .automatic = true,
#ifdef AI_DIALOG_PUSH_TO_TALK
        .input = ws_dialog_input
#endif
    };
    assert(!ai_controller_init(&controller, &ops));
    assert_display("Offline");
    ai_controller_network(&controller, true, now_ms);
    assert(state() == AI_CONNECTING && !input_open);
    assert_display("Connecting");
    lifecycle(0, CONVAI_EV_UPDATED); /* Prior to our update, this cannot arm input. */
    lifecycle(0, CONVAI_EV_CONNECTED);
    pump();
#ifdef AI_DIALOG_PUSH_TO_TALK
    assert(updates == 1 && state() == AI_CONNECTING && !input_open);
    pump();
    assert(state() == AI_CONNECTING && !input_open);
    lifecycle(0, CONVAI_EV_UPDATED);
    pump();
#endif
    assert(state() == AI_LISTENING);
}

#ifdef AI_DIALOG_AUTO
static void auto_status(void) {
    assert(recording);
    assert_display("Listening");
    status(0, CONVAI_STATUS_THINKING);
    pump();
    assert_display("Thinking");
    status(0, CONVAI_STATUS_ANSWERING);
    audio(0, 20);
    status(0, CONVAI_STATUS_ANSWER_FINISHED);
    pump();
    assert(recording && output_count);
    assert_display("Speaking");
    played();
    pump();
    assert(recording);
    assert_display("Listening");

    lifecycle(0, CONVAI_EV_DISCONNECTED);
    pump();
    assert(!recording && !sdk_active);
    assert_display("Error -21 - retrying");
    ai_controller_tick(&controller, now_ms + 1000);
    assert_display("Connecting");
    ai_controller_network(&controller, false, now_ms + 1000);
    assert_display("Offline");
}

static void auto_drains(void) {
    assert(recording && opens == 1 && !updates);
    captured(160, 700);
    pump();
    assert(appends == 1 && uploaded_count == 320 && !commits && !response_attempts);
    status(0, CONVAI_STATUS_ANSWERING);
    audio(0, 2200);
    pump();
    assert(writes == 3 && output_count == 3 && state() == AI_SPEAKING);
    status(0, CONVAI_STATUS_ANSWER_FINISHED);
    status(0, CONVAI_STATUS_LISTENING);
    pump();
    assert(state() == AI_SPEAKING && writes == 3);
    played();
    pump();
    played();
    pump();
    assert(output_count && state() == AI_SPEAKING);
    played();
    pump();
    assert(!output_open && state() == AI_LISTENING && recording);
}
#endif

#ifdef AI_DIALOG_PUSH_TO_TALK
static void deliver_key(ai_input_action_t action, uint32_t press) {
    ai_message_t message = {.kind = AI_MESSAGE_INPUT,
        .data.input = {.action = action, .session = controller.app.view.session,
                       .press = press, .at_us = now_us}};
    ai_controller_receive(&controller, &message, now_ms);
}
static void key(ai_input_action_t action, uint32_t press) {
    if (action == AI_PRESS) ws_capture_press(press);
    else ws_capture_signal(press, action == AI_CANCEL);
    deliver_key(action, press);
}
static void check_packet(size_t start, size_t count, int16_t value) {
    for (size_t i = 0; i < count; ++i) {
        assert(uploaded[start + i] == ai_alaw_encode(value));
        assert(uploaded[start + count + i] == ai_alaw_encode(0));
    }
}
static void answer_manual_turn(unsigned id, size_t size) {
    assert(sdk[id].committed && sdk[id].response_requested);
    status(id, CONVAI_STATUS_ANSWERING);
    audio(id, size);
}

static void ptt_status(void) {
    assert(!input_open && !recording && !opens);
    ai_view_t idle = assert_display("Connected - hold Start");
    ai_view_t same = ws_dialog_view(&controller);
    assert(!ai_screen_view_changed(&idle, &same));

    ws_capture_press(1);
    ws_capture_signal(1, false);
    deliver_key(AI_PRESS, 1);
    assert(!input_open && !recording && !opens && state() == AI_LISTENING);
    assert_display("Connected - hold Start");
    deliver_key(AI_RELEASE, 1);
    pump();
    assert(!appends && !commit_attempts && !response_attempts);
    assert_display("Connected - hold Start");

    key(AI_PRESS, 2);
    assert(recording && input_open && state() == AI_LISTENING);
    ai_view_t listening = assert_display("Listening...");
    assert(ai_screen_view_changed(&idle, &listening));
    assert(!ws_capture_running(controller.round + 1));
    captured(160, 1000);
    key(AI_CANCEL, 2);
    pump();
    assert(!input_open && !appends && !commit_attempts && !response_attempts);
    ai_view_t canceled = assert_display("Connected - hold Start");
    assert(ai_screen_view_changed(&listening, &canceled));

    key(AI_PRESS, 3);
    assert_display("Listening...");
    key(AI_RELEASE, 3);
    pump();
    assert(!input_open && !appends && !commit_attempts && !response_attempts);
    assert_display("Connected - hold Start");

    key(AI_PRESS, 4);
    assert_display("Listening...");
    captured(160, -1700);
    ws_capture_signal(4, false);
    assert(!input_open && state() == AI_LISTENING);
    ai_view_t released = assert_display("Connected - hold Start");
    assert(ai_screen_view_changed(&listening, &released));
    deliver_key(AI_RELEASE, 4);
    assert_display("Processing...");
    pump();
    assert(appends == 1 && commits == 1 && response_attempts == 1);
    assert_display("Processing...");

    status(0, CONVAI_STATUS_ANSWERING);
    pump();
    assert(state() == AI_SPEAKING && !output_open);
    ai_view_t waiting = assert_display("Processing...");
    audio(0, 2200);
    status(0, CONVAI_STATUS_ANSWER_FINISHED);
    pump();
    assert(state() == AI_SPEAKING && output_open && output_count);
    ai_view_t playing = assert_display("Speaking...");
    assert(ai_screen_view_changed(&waiting, &playing));
    assert(!ws_output_running(controller.round + 1));
    for (unsigned i = 0; i < 8 && output_open; ++i) {
        assert_display("Speaking...");
        played();
        pump();
    }
    assert(!output_open && state() == AI_LISTENING);
    assert_display("Connected - hold Start");
}

static void manual_response(void) {
    /* The server can send an initial reply before the first input. */
    status(0, CONVAI_STATUS_THINKING);
    pump();
    assert(state() == AI_LISTENING && !input_open && !response_attempts);
    status(0, CONVAI_STATUS_ANSWERING);
    audio(0, 20);
    status(0, CONVAI_STATUS_ANSWER_FINISHED);
    pump();
    assert(state() == AI_LISTENING && !writes && !response_attempts);

    key(AI_PRESS, 1);
    captured(160, 1500);
    now_us += 20000;
    pump();
    assert(!appends && !commit_attempts && !response_attempts);
    key(AI_RELEASE, 1);
    pump();
    assert(appends == 1 && commit_attempts == 1 && commits == 1);
    assert(state() == AI_THINKING);
    /* Commit acknowledges the input buffer. The server only answers after
     * receiving an explicit response.create while VAD is disabled. */
    assert(response_attempts == 1);
    answer_manual_turn(0, 20);
    status(0, CONVAI_STATUS_ANSWER_FINISHED);
    pump();
    assert(state() == AI_SPEAKING && writes == 1);
    played();
    pump();
    assert(state() == AI_LISTENING && commit_attempts == 1 && response_attempts == 1);
}
static void manual_response_failure(bool reject_commit) {
    key(AI_PRESS, 1);
    captured(160, 1500);
    now_us += 20000;
    key(AI_RELEASE, 1);
    fail_commit = reject_commit;
    fail_response = !reject_commit;
    pump();
    assert(state() == AI_ERROR && !controller.app.view.active && !sdk_active);
    assert(appends == 1 && commit_attempts == 1 && commits == (reject_commit ? 0u : 1u));
    assert(response_attempts == (reject_commit ? 0u : 1u) && !sdk[0].response_requested);
    pump();
    assert(commit_attempts == 1 && response_attempts == (reject_commit ? 0u : 1u));
}

static int16_t frame_sample(unsigned frame) {
    int16_t value = (int16_t)(400 + frame * 67);
    return frame % 2 ? (int16_t)-value : value;
}

static void capture_frames(uint32_t press, unsigned frames) {
    key(AI_PRESS, press);
    for (unsigned i = 0; i < frames; ++i) {
        captured(160, frame_sample(i));
        now_us += 20000;
        ws_win_media_service();
    }
}

static void manual_late_audio(bool after_drain) {
    capture_frames(1, 1);
    key(AI_RELEASE, 1);
    pump();
    assert(sdk[0].response_requested && commits == 1 && state() == AI_THINKING);

    status(0, CONVAI_STATUS_ANSWERING);
    status(0, CONVAI_STATUS_ANSWER_FINISHED);
    status(0, CONVAI_STATUS_IDLE);
    if (after_drain) {
        pump();
        assert(state() == AI_LISTENING && ws_output_drained(controller.round));
        assert_display("Connected - hold Start");
    }

    audio(0, 20);
    status(0, CONVAI_STATUS_ANSWER_FINISHED);
    pump();
    assert(writes == 1 && output_count == 1 && state() == AI_SPEAKING);
    assert(output_queue[0]->dwBufferLength == 20 * sizeof(int16_t));
    assert_display("Speaking...");
    pump();
    assert(state() == AI_SPEAKING && !ws_output_drained(controller.round));

    /* The media worker has closed the device, but the owner has yet to
     * observe the drain. A late frame must invalidate that observation. */
    played();
    ws_win_media_service();
    assert(!output_open && ws_output_drained(controller.round));
    audio(0, 30);
    assert(!ws_output_drained(controller.round));
    pump();
    assert(writes == 2 && output_count == 1 && state() == AI_SPEAKING);
    assert(output_queue[0]->dwBufferLength == 30 * sizeof(int16_t));
    played();
    pump();
    assert(!output_open && !input_open && state() == AI_LISTENING);
    assert_display("Connected - hold Start");

    status(0, CONVAI_STATUS_ANSWER_FINISHED);
    assert(!count);
    pump();
    assert(!output_open && writes == 2 && state() == AI_LISTENING);
    assert(commits == 1 && response_attempts == 1);
}

static void manual_startup_reply(bool late_finish) {
    capture_frames(1, 2);
    key(AI_RELEASE, 1);
    network_rejections[AUDIO_APPEND] = 1;
    pump();
    uint32_t retry_at = now_ms + 10;
    uint32_t session = controller.app.view.session;
    assert(state() == AI_THINKING && !input_open);
    assert(append_attempts == 1 && rejected[AUDIO_APPEND] == 1 && !appends);
    assert(!commit_attempts && !response_attempts);

    if (late_finish) {
        status(0, CONVAI_STATUS_THINKING);
        pump_at(retry_at - 1);
        assert(state() == AI_THINKING && controller.app.view.active && sdk_active);
        assert(append_attempts == 1 && !commit_attempts && !response_attempts);
    }
    status(0, CONVAI_STATUS_ANSWERING);
    audio(0, 20);
    if (!late_finish) status(0, CONVAI_STATUS_ANSWER_FINISHED);
    pump_at(retry_at);
    assert(state() == AI_THINKING && controller.app.view.active && sdk_active);
    assert(controller.app.view.session == session && engines == 1 && !destroys);
    assert(!writes && !output_open);
    assert(append_attempts == 3 && appends == 2 && uploaded_count == 640);
    check_packet(0, 160, frame_sample(0));
    check_packet(320, 160, frame_sample(1));
    assert(commit_attempts == 1 && commits == 1 && response_attempts == 1);
    assert(sdk[0].response_requested);

    if (late_finish) {
        /* The startup reply was never admitted, even if its end trails the request. */
        audio(0, 20);
        status(0, CONVAI_STATUS_ANSWER_FINISHED);
        pump();
        assert(state() == AI_THINKING && !writes && !output_open);
    }
    answer_manual_turn(0, 20);
    status(0, CONVAI_STATUS_ANSWER_FINISHED);
    pump();
    assert(state() == AI_SPEAKING && writes == 1 && output_count == 1);
    assert(output_queue[0]->dwBufferLength == 40);
    played();
    pump();
    assert(state() == AI_LISTENING && !output_open);
    assert(append_attempts == 3 && commit_attempts == 1 && response_attempts == 1);
}

static void drain_send_queue(sdk_t *instance, size_t bytes) {
    instance->queued -= bytes < instance->queued ? bytes : instance->queued;
}

static void manual_send_queue(void) {
    enum { FRAMES = 80, TAIL_SAMPLES = 40 };
    limit_queue = true;
    capture_frames(1, FRAMES);
    assert(!append_attempts && !commit_attempts && !response_attempts);
    tail_count = 80;
    tail = -1700;
    release_position = FRAMES * 160 + TAIL_SAMPLES;
    now_us += 5000;
    key(AI_RELEASE, 1);
    for (unsigned i = 0; i < 1000 && !sdk[0].response_requested; ++i) {
        if (i % 5 == 4) drain_send_queue(&sdk[0], 524);
        pump_at(now_ms + 5);
        assert(state() == AI_THINKING && !input_open);
    }
    assert(rejected[AUDIO_APPEND] && append_attempts == appends + rejected[AUDIO_APPEND]);
    assert(appends == FRAMES + 1 && uploaded_count == FRAMES * 320 + TAIL_SAMPLES * 2);
    for (unsigned i = 0; i < FRAMES; ++i) check_packet(i * 320, 160, frame_sample(i));
    check_packet(FRAMES * 320, TAIL_SAMPLES, tail);
    assert(commits == 1 && sdk[0].response_requested);
    answer_manual_turn(0, 20);
    status(0, CONVAI_STATUS_ANSWER_FINISHED);
    pump();
    assert(state() == AI_SPEAKING && writes == 1);
}

static void manual_send_stages(void) {
    capture_frames(1, 1);
    key(AI_RELEASE, 1);
    for (unsigned i = 0; i < SEND_STAGES; ++i) network_rejections[i] = 1;
    pump();
    assert(append_attempts == 1 && !appends && !commit_attempts && !response_attempts);
    pump_at(now_ms + 9);
    assert(append_attempts == 1);
    pump();
    assert(append_attempts == 2 && appends == 1 && commit_attempts == 1 && !commits);
    pump_at(now_ms + 9);
    assert(commit_attempts == 1 && !response_attempts);
    pump();
    assert(commit_attempts == 2 && commits == 1 && response_attempts == 1 && !sdk[0].response_requested);
    status(0, CONVAI_STATUS_ANSWERING);
    audio(0, 20);
    status(0, CONVAI_STATUS_ANSWER_FINISHED);
    pump_at(now_ms + 9);
    assert(state() == AI_THINKING && !writes && response_attempts == 1);
    pump();
    assert(append_attempts == 2 && commit_attempts == 2 && commits == 1 && response_attempts == 2);
    assert(uploaded_count == 320 && sdk[0].response_requested);
    check_packet(0, 160, frame_sample(0));
    pump_at(now_ms + 500);
    assert(append_attempts == 2 && commit_attempts == 2 && response_attempts == 2);
}

static void manual_send_timeout(enum send_stage stage) {
    capture_frames(1, 2);
    key(AI_RELEASE, 1);
    network_rejections[stage] = UINT32_MAX;
    uint32_t started = UINT32_MAX - 24;
    for (unsigned i = 0; i < 2000; ++i) {
        pump_at(started + i);
        assert(state() == AI_THINKING && sdk_active);
    }
    assert(rejected[stage] >= 20 && rejected[stage] < 32);
    unsigned before = rejected[stage];
    pump_at(started + 2000);
    assert(state() == AI_ERROR && !sdk_active && !controller.app.view.active);
    assert(controller.app.view.error == (stage == RESPONSE_CREATE ? -26 : -24));
    assert(rejected[stage] == before && !sdk[0].response_requested && !input_open);
    assert(appends == (stage == AUDIO_APPEND ? 0u : 2u));
    assert(commits == (stage == RESPONSE_CREATE ? 1u : 0u));
    assert(response_attempts == (stage == RESPONSE_CREATE ? before : 0u));
    pump_at(now_ms + 100);
    assert(rejected[stage] == before);
}

static void manual_send_turn_timeout(void) {
    limit_queue = true;
    capture_frames(1, 80);
    key(AI_RELEASE, 1);
    uint32_t started = now_ms + 1;
    pump_at(started);
    pump();
    unsigned initial = appends;
    assert(rejected[AUDIO_APPEND] == 1 && initial > 0);
    /* Make continuous progress below the per-frame timeout while exceeding
     * the whole-turn budget. Each drain admits exactly one more frame. */
    for (unsigned i = 1; i <= 31; ++i) {
        drain_send_queue(&sdk[0], 524);
        pump_at(started + i * 1900);
        assert(state() == AI_THINKING && appends == initial + i);
    }
    pump_at(started + 59999);
    assert(state() == AI_THINKING);
    pump_at(started + 60000);
    assert(state() == AI_ERROR && controller.app.view.error == -24 && !sdk_active);
    assert(!commit_attempts && !response_attempts);
}

static void ready_replacement(void) {
    assert(engines == 2 && destroys == 1);
    lifecycle(1, CONVAI_EV_CONNECTED);
    pump();
    lifecycle(1, CONVAI_EV_UPDATED);
    pump();
    pump();
    assert(state() == AI_LISTENING);
}

static void manual_late_audio_revoked(bool cancel) {
    capture_frames(1, 1);
    key(AI_RELEASE, 1);
    pump();
    answer_manual_turn(0, 20);
    status(0, CONVAI_STATUS_ANSWER_FINISHED);
    pump();
    assert(writes == 1 && output_count == 1);
    played();
    pump();
    assert(state() == AI_LISTENING && !output_open);

    if (cancel) {
        ai_input_t input = {.action = AI_CANCEL, .press = 1, .session = controller.app.view.session};
        assert(!ws_dialog_input(NULL, &input, controller.round, false));
    } else {
        lifecycle(0, CONVAI_EV_DISCONNECTED);
    }
    audio(0, 3200);
    status(0, CONVAI_STATUS_ANSWER_FINISHED);
    pump();
    assert(!output_open && !input_open && writes == 1);
    assert(commits == 1 && response_attempts == 1 && destroys == 1);
    if (cancel) {
        ready_replacement();
        status(0, CONVAI_STATUS_ANSWERING);
        audio(0, 3200);
        pump();
        assert(writes == 1 && !output_open && state() == AI_LISTENING);
    } else {
        assert(!controller.app.view.active && state() == AI_ERROR && controller.app.view.error == -21);
    }
}

static void manual_send_disconnect(convai_event_code_e event) {
    limit_queue = true;
    sdk[0].queued = SDK_QUEUE_CAPACITY - 524;
    uint32_t session = controller.app.view.session;
    capture_frames(1, 2);
    key(AI_RELEASE, 1);
    pump();
    assert(appends == 1 && append_attempts == 2 && rejected[AUDIO_APPEND] == 1);
    assert(!commit_attempts && !response_attempts);
    lifecycle(0, event);
    pump_at(now_ms + 10);
    assert(state() == AI_ERROR && !controller.app.view.active && !sdk_active);
    assert(controller.app.view.error == (event == CONVAI_EV_DISCONNECTED ? -21 : -22));
    assert(append_attempts == 2 && !commit_attempts);
    uint32_t due = now_ms + 1000;
    ai_controller_tick(&controller, due - 1);
    assert(engines == 1);
    ai_controller_tick(&controller, due);
    now_ms = due;
    assert(controller.app.view.session != session);
    status(0, CONVAI_STATUS_ANSWERING);
    lifecycle(0, CONVAI_EV_FAILED);
    ready_replacement();
    assert(!sdk[1].appended && append_attempts == 2 && !commit_attempts && !response_attempts);
    capture_frames(2, 1);
    key(AI_RELEASE, 2);
    pump();
    assert(sdk[1].appended == 320 && sdk[1].response_requested && uploaded_count == 640);
    assert(append_attempts == 3 && commit_attempts == 1 && response_attempts == 1);
    check_packet(320, 160, frame_sample(0));
}

static void manual_send_cancel(void) {
    capture_frames(1, 1);
    key(AI_RELEASE, 1);
    network_rejections[RESPONSE_CREATE] = 1;
    pump();
    assert(state() == AI_THINKING && commits == 1 && response_attempts == 1 && !sdk[0].response_requested);
    /* Cancel at the cloud owner boundary after the controller accepted
     * release, while the remaining action still belongs to this epoch. */
    ai_input_t cancel = {.action = AI_CANCEL, .press = 1, .session = controller.app.view.session};
    assert(!ws_dialog_input(NULL, &cancel, controller.round + 1, false));
    pump_at(now_ms + 9);
    assert(state() == AI_THINKING && engines == 1);
    assert(!ws_dialog_input(NULL, &cancel, controller.round, false));
    pump();
    ready_replacement();
    assert(controller.app.view.session == cancel.session);
    assert(response_attempts == 1 && commit_attempts == 1 && !sdk[1].appended);
    status(0, CONVAI_STATUS_ANSWERING);
    lifecycle(0, CONVAI_EV_FAILED);
    capture_frames(2, 1);
    key(AI_RELEASE, 2);
    pump();
    assert(state() == AI_THINKING && !writes && !sdk[0].response_requested);
    assert(sdk[1].response_requested && appends == 2 && commits == 2 && response_attempts == 2);
}

static void release_before_owner(void) {
    start_samples = 160;
    key(AI_PRESS, 1);
    assert(recording && opens == 1 && !appends);
    /* The release-time device position includes 40 valid samples in the
     * partial buffer. Another 40 arrive before WinMM finishes stopping. */
    release_position = 200;
    position_in_bytes = true;
    tail_count = 80;
    tail = -1700;
    now_us += 2500;
    ws_capture_signal(1, false);
    assert(!recording && !input_open && stopped == 1 && !appends);
    for (unsigned i = 0; i < 3; ++i) pump();
    assert(!appends && !commits);
    key(AI_RELEASE, 1);
    pump();
    assert(appends == 2 && commits == 1 && uploaded_count == 400);
    check_packet(0, 160, 1800);
    check_packet(320, 40, -1700);
}

static void adjacent_rounds(void) {
    key(AI_PRESS, 1);
    captured(160, 1000);
    now_us += 20000;
    key(AI_RELEASE, 1);
    pump();
    assert(commits == 1);
    answer_manual_turn(0, 20);
    status(0, CONVAI_STATUS_ANSWER_FINISHED);
    pump();
    played();
    pump();
    assert(state() == AI_LISTENING && writes == 1);

    uint32_t session = controller.app.view.session;
    key(AI_PRESS, 2);
    assert(recording && !output_open);
    captured(160, -1800);
    now_us += 20000;
    key(AI_RELEASE, 2);
    pump();
    assert(engines == 2 && destroys == 1 && !interrupts && commits == 1);
    lifecycle(1, CONVAI_EV_CONNECTED);
    pump();
    lifecycle(1, CONVAI_EV_UPDATED);
    pump();
    pump();
    assert(commits == 2 && controller.app.view.session == session);
    status(0, CONVAI_STATUS_ANSWERING);
    audio(0, 3200);
    status(0, CONVAI_STATUS_ANSWER_FINISHED);
    pump();
    assert(state() == AI_THINKING && writes == 1);
    assert(sdk[1].response_requested);
    status(1, CONVAI_STATUS_ANSWERING);
    audio(0, 3200);
    status(0, CONVAI_STATUS_INTERRUPTED);
    audio(1, 20);
    status(1, CONVAI_STATUS_ANSWER_FINISHED);
    pump();
    assert(writes == 2 && state() == AI_SPEAKING);
    played();
    pump();
    assert(state() == AI_LISTENING);
}
static void hold_boundaries(void) {
    assert(!input_open && !uploaded_count);
    key(AI_PRESS, 4);
    assert(recording && opens == 1);
    captured(160, 1000);
    pump();
    assert(!uploaded_count);
    tail_count = 80; tail = -1700;
    release_position = 200;
    now_us += 25000; /* 200 samples, cutting through the returned tail. */
    key(AI_RELEASE, 4);
    key(AI_RELEASE, 4);
    assert(!input_open && stopped == 1 && !commits && !uploaded_count);
    uint8_t stale[320];
    assert(ws_capture_read(controller.round + 1, stale, sizeof(stale)) == 0);
    pump();
    assert(appends == 2 && commits == 1 && uploaded_count == 400 && state() == AI_THINKING);
    check_packet(0, 160, 1000);
    check_packet(320, 40, -1700);
    answer_manual_turn(0, 1600);
    status(0, CONVAI_STATUS_ANSWER_FINISHED);
    for (unsigned i = 0; i < 8 && (state() == AI_THINKING || state() == AI_SPEAKING); ++i) {
        pump();
        played();
    }
    assert(!input_open && opens == 1 && state() == AI_LISTENING);

    key(AI_PRESS, 5);
    assert(recording);
    key(AI_RELEASE, 5);
    pump();
    assert(engines == 2 && commits == 1 && !interrupts);
    lifecycle(1, CONVAI_EV_CONNECTED);
    pump();
    lifecycle(1, CONVAI_EV_UPDATED);
    pump();
    pump();
    assert(commits == 1 && appends == 2 && state() == AI_LISTENING);

    ws_capture_press(25);
    ws_capture_signal(25, false);
    deliver_key(AI_PRESS, 25);
    deliver_key(AI_RELEASE, 25);
    pump();
    assert(opens == 2 && commits == 1 && appends == 2 && state() == AI_LISTENING);

    key(AI_PRESS, 6);
    captured(160, 2400);
    pump();
    release_position = 100;
    now_us += 12500; /* Some staged samples are newer than this release. */
    key(AI_RELEASE, 6);
    pump();
    assert(commits == 2 && appends == 3 && uploaded_count == 600);
    check_packet(400, 100, 2400);
    status(1, CONVAI_STATUS_INTERRUPTED);
    pump();

    key(AI_PRESS, 7);
    captured(160, 3900);
    pump();
    key(AI_CANCEL, 7);
    pump();
    assert(!input_open && commits == 2 && appends == 3);
    assert(engines == 3 && !interrupts);
    lifecycle(2, CONVAI_EV_CONNECTED);
    pump();
    lifecycle(2, CONVAI_EV_UPDATED);
    pump();

    key(AI_PRESS, 8);
    captured(160, 1000);
    now_us += 20000;
    key(AI_RELEASE, 8);
    fail_send = true;
    pump();
    assert(state() == AI_ERROR && !controller.app.view.active && commits == 2);
    assert(response_attempts == 2);
}
static void barge_in(bool late) {
    key(AI_PRESS, 9);
    captured(160, 1000);
    now_us += 20000;
    key(AI_RELEASE, 9);
    pump();
    assert(commits == 1);
    if (late) {
        assert(sdk[0].response_requested);
        status(0, CONVAI_STATUS_ANSWERING);
        status(0, CONVAI_STATUS_ANSWER_FINISHED);
        pump();
        assert(state() == AI_LISTENING && !output_open);
        audio(0, 2200);
    } else {
        answer_manual_turn(0, 2200);
    }
    pump();
    assert(state() == AI_SPEAKING && output_count == 3);
    assert_display("Speaking...");
    uint32_t old_round = controller.round;
    key(AI_PRESS, 10);
    assert(recording && !output_open && !interrupts && played_resets == 1);
    assert(controller.round != old_round && state() == AI_LISTENING);
    assert_display("Listening...");
    if (late) {
        audio(0, 3200); /* The press invalidates the old token before teardown. */
        status(0, CONVAI_STATUS_ANSWER_FINISHED);
        ws_win_media_service();
        assert(!output_open && writes == 3);
    }
    pump();
    assert(interrupts == 1 && engines == 2 && destroys == 1 && recording);
    audio(0, 3200);
    status(0, CONVAI_STATUS_ANSWER_FINISHED);
    status(0, CONVAI_STATUS_INTERRUPTED);
    lifecycle(0, CONVAI_EV_FAILED);
    ai_event_t drained = {.type = AI_TURN_FINISHED, .session = controller.app.view.session};
    ws_post_round(&drained, old_round);
    captured(160, -2200);
    now_us += 20000;
    ws_capture_signal(10, false); /* The device closes before the owner consumes release. */
    assert(!input_open);
    key(AI_RELEASE, 10);
    pump();
    assert(commits == 1 && appends == 1 && state() == AI_THINKING && writes == 3);
    lifecycle(1, CONVAI_EV_CONNECTED);
    pump();
    assert(updates == 2 && commits == 1);
    lifecycle(1, CONVAI_EV_UPDATED);
    pump();
    pump();
    assert(commits == 2 && appends == 2 && uploaded_count == 640);
    check_packet(320, 160, -2200);
    assert(sdk[1].response_requested);
    status(1, CONVAI_STATUS_ANSWERING);
    audio(0, 3200); /* Even after the new reply opens, old audio cannot enter it. */
    audio(1, 20);
    status(1, CONVAI_STATUS_ANSWER_FINISHED);
    pump();
    assert(writes == 4 && state() == AI_SPEAKING);
    played();
    pump();
    assert(state() == AI_LISTENING);
}
#endif

int main(int argc, char **argv) {
    _set_error_mode(_OUT_TO_STDERR);
    assert(argc == 2);
    init();
#ifdef AI_DIALOG_AUTO
    if (!strcmp(argv[1], "auto")) auto_drains();
    else if (!strcmp(argv[1], "status")) auto_status();
    else assert(false);
#else
    if (!strcmp(argv[1], "status")) ptt_status();
    else if (!strcmp(argv[1], "hold")) hold_boundaries();
    else if (!strcmp(argv[1], "barge")) barge_in(false);
    else if (!strcmp(argv[1], "late-audio-barge")) barge_in(true);
    else if (!strcmp(argv[1], "release")) release_before_owner();
    else if (!strcmp(argv[1], "adjacent")) adjacent_rounds();
    else if (!strcmp(argv[1], "manual-response")) manual_response();
    else if (!strcmp(argv[1], "late-audio-draining")) manual_late_audio(false);
    else if (!strcmp(argv[1], "late-audio-drained")) manual_late_audio(true);
    else if (!strcmp(argv[1], "late-audio-cancel")) manual_late_audio_revoked(true);
    else if (!strcmp(argv[1], "late-audio-disconnect")) manual_late_audio_revoked(false);
    else if (!strcmp(argv[1], "commit-error")) manual_response_failure(true);
    else if (!strcmp(argv[1], "response-error")) manual_response_failure(false);
    else if (!strcmp(argv[1], "startup-reply")) manual_startup_reply(false);
    else if (!strcmp(argv[1], "startup-late-finish")) manual_startup_reply(true);
    else if (!strcmp(argv[1], "send-queue")) manual_send_queue();
    else if (!strcmp(argv[1], "send-stages")) manual_send_stages();
    else if (!strcmp(argv[1], "append-timeout")) manual_send_timeout(AUDIO_APPEND);
    else if (!strcmp(argv[1], "commit-timeout")) manual_send_timeout(AUDIO_COMMIT);
    else if (!strcmp(argv[1], "response-timeout")) manual_send_timeout(RESPONSE_CREATE);
    else if (!strcmp(argv[1], "turn-timeout")) manual_send_turn_timeout();
    else if (!strcmp(argv[1], "send-disconnect")) manual_send_disconnect(CONVAI_EV_DISCONNECTED);
    else if (!strcmp(argv[1], "send-failed")) manual_send_disconnect(CONVAI_EV_FAILED);
    else if (!strcmp(argv[1], "send-cancel")) manual_send_cancel();
#ifdef TEST_SDK_SESSION_UPDATE
    else if (!strcmp(argv[1], "session-update")) {
        assert(updates == 1 && !input_open && !appends && !commits && !response_attempts);
    }
#endif
    else assert(false);
#endif
    ai_controller_network(&controller, false, ++now_ms);
    assert(!sdk_active && !input_open && !output_open && state() == AI_OFFLINE);
}