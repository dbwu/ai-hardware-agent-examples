#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include "ai_cloud.h"
#include "convai_api.h"
#include "ws_dialog_cloud.h"
#include "ws_win_media.h"
#include <stdio.h>

#ifdef AI_DIALOG_PUSH_TO_TALK
static const bool manual = true;
#else
static const bool manual = false;
#endif

enum transport_phase { CLOSED, CONNECTING, NEED_UPDATE, UPDATING, ARMING, READY, BROKEN };
/* DRAINED is still an admitted PTT reply. The SDK's completion status is a
 * generation hint, and its public callbacks have no audio end fence. */
enum reply_phase { QUIET, AWAITING_REPLY, PLAYING, DRAINING, DRAINED };
enum upload_phase { UPLOAD_IDLE, APPEND_PENDING, COMMIT_PENDING, RESPONSE_PENDING };
enum {
    CLOUD_START_FAILED = -20, CLOUD_DISCONNECTED = -21, CLOUD_FAILED = -22,
    CLOUD_UPDATE_FAILED = -23, CLOUD_SEND_FAILED = -24, CLOUD_INTERRUPT_FAILED = -25,
    CLOUD_RESPONSE_FAILED = -26
};
enum {
    SEND_BUDGET = 12, SEND_RETRY_FIRST_MS = 10, SEND_RETRY_MAX_MS = 80,
    SEND_STALL_TIMEOUT_MS = 2000, SEND_TURN_TIMEOUT_MS = 60000
};
static ai_cloud_config_t cfg;
static CRITICAL_SECTION lock;
static bool initialized;
static convai_engine_t engine; /* Owner only. */
static uintptr_t generation, token;
static uint32_t session, round, reply_round;
static enum transport_phase phase;
static enum reply_phase reply;
static bool connected_posted, rotating, replace_transport, interrupt_transport;
static bool held;
static uint32_t replacement_started;
static int cleanup_error;

/* Only the owner advances the upload. A sealed turn binds its engine once
 * READY, including when a new engine is still connecting after barge-in. */
static struct {
    enum upload_phase stage;
    uintptr_t token;
    uint32_t round, started, stalled, last_attempt, delay;
    uint8_t frame[320];
    size_t size, bytes;
    unsigned frames, rejections;
} upload;

/* Called with lock held. */
static void clear_upload(void) {
    upload.stage = UPLOAD_IDLE;
    upload.token = 0;
    upload.size = 0;
}

static void retire_transport(bool cut) {
    token = 0;
    reply_round = 0;
    reply = QUIET;
    rotating = replace_transport = true;
    interrupt_transport = cut;
    phase = CONNECTING;
}

/* The callback data describes the engine which produced the event. Invalidate
 * its token under the same lock used to admit downlink before stopping it. */
static bool current(void *ctx) {
    return token && (uintptr_t)ctx == token && phase != BROKEN;
}

static void post(ai_event_type_t type, int error, uint32_t epoch) {
    ai_event_t event = {.type = type, .session = session, .error = error};
    ws_post_round(&event, epoch);
}

static void fail(ai_event_type_t type, int reason) {
    if (phase == CLOSED || phase == BROKEN) return;
    phase = BROKEN;
    post(type, reason, 0);
}

static void on_event(convai_engine_t handle, convai_event_t *event, void *ctx) {
    (void)handle;
    if (!event) return;
    EnterCriticalSection(&lock);
    if (current(ctx)) {
        switch (event->code) {
        case CONVAI_EV_CONNECTED:
            if (phase == CONNECTING) phase = manual ? NEED_UPDATE : ARMING;
            break;
        case CONVAI_EV_UPDATED:
            /* Only our single outstanding update can advance local setup.
             * The SDK event carries no configuration echo. */
            if (phase == UPDATING) phase = ARMING;
            break;
        case CONVAI_EV_DISCONNECTED: fail(AI_DISCONNECTED, CLOUD_DISCONNECTED); break;
        case CONVAI_EV_FAILED: fail(AI_FAILED, CLOUD_FAILED); break;
        }
    }
    LeaveCriticalSection(&lock);
}

static void on_status(convai_engine_t handle, convai_status_e status, void *ctx) {
    (void)handle;
    EnterCriticalSection(&lock);
    if (!current(ctx) || phase != READY) goto done;
    switch (status) {
    case CONVAI_STATUS_THINKING:
        if (!manual && reply == QUIET) post(AI_PROCESSING, 0, reply_round);
        break;
    case CONVAI_STATUS_LISTENING:
        if (!manual && reply == QUIET) post(AI_HEARING, 0, reply_round);
        break;
    case CONVAI_STATUS_ANSWERING:
        /* A PTT engine can report a startup reply during upload. Only an
         * accepted response.create moves the manual turn to AWAITING_REPLY. */
        if (reply == AWAITING_REPLY || (!manual && reply == QUIET)) {
            if (ws_output_reset(reply_round)) fail(AI_FAILED, -6);
            else {
                reply = PLAYING;
                post(AI_ANSWERING, 0, reply_round);
            }
        }
        break;
    case CONVAI_STATUS_ANSWER_FINISHED:
        if (reply == PLAYING) {
            reply = DRAINING;
            ws_output_finish(reply_round);
        }
        break;
    case CONVAI_STATUS_INTERRUPTED:
        if (reply != QUIET) {
            if (ws_output_reset(reply_round)) fail(AI_FAILED, -6);
            else {
                reply = QUIET;
                post(AI_HEARING, 0, reply_round);
            }
        }
        break;
    default: break;
    }
done:
    LeaveCriticalSection(&lock);
}

static void on_audio(convai_engine_t handle, const void *data, size_t size,
                     const convai_audio_frame_info_t *info, void *ctx) {
    (void)handle;
    if (!data || !size) return;
    EnterCriticalSection(&lock);
    if (current(ctx) && phase == READY &&
        (reply == PLAYING || (manual && (reply == DRAINING || reply == DRAINED)))) {
        if ((info && info->data_type != CONVAI_AUDIO_DATA_TYPE_G711A) ||
            ws_output_push(reply_round, data, size)) {
            fail(AI_FAILED, -3);
        } else if (reply == DRAINED) {
            reply = DRAINING;
            post(AI_ANSWERING, 0, reply_round);
        }
    }
    LeaveCriticalSection(&lock);
}

static int open_transport(void) {
    static const convai_event_handler_t handler = {
        .on_convai_event = on_event,
        .on_convai_conversation_status = on_status,
        .on_convai_audio_data = on_audio
    };
    EnterCriticalSection(&lock);
    if (!++generation) ++generation;
    token = generation;
    phase = CONNECTING;
    LeaveCriticalSection(&lock);
    int rc = convai_create(&engine, cfg.config_json, &handler, (void *)generation);
    if (!rc) {
        convai_opt_t opt = {.mode = CONVAI_MODE_WS, .agent_id = cfg.agent_id,
                            .params = cfg.startup_json};
        rc = convai_start(engine, &opt);
    }
    if (rc) printf("[ai_cloud] Windows SDK startup failed (%d)\n", rc);
    return rc ? CLOUD_START_FAILED : 0;
}

static int close_transport(void) {
    if (!engine) return 0;
    int rc = convai_stop(engine);
    convai_destroy(engine);
    engine = NULL;
    return rc;
}

int ai_cloud_init(const ai_cloud_config_t *config) {
    if (!config || !config->config_json || !config->agent_id || !config->agent_id[0] || engine)
        return -1;
    if (!initialized) {
        InitializeCriticalSection(&lock);
        initialized = true;
    }
    cfg = *config;
    return 0;
}

int ai_cloud_start(void *ctx, uint32_t id) {
    (void)ctx;
    if (!initialized || engine || cleanup_error) return CLOUD_START_FAILED;
    session = id;
    return open_transport();
}

int ai_cloud_stop(void *ctx) {
    (void)ctx;
    if (!initialized) return 0;
    EnterCriticalSection(&lock);
    token = 0;
    phase = CLOSED;
    reply = QUIET;
    connected_posted = rotating = replace_transport = interrupt_transport = false;
    held = false;
    clear_upload();
    round = reply_round = 0;
    LeaveCriticalSection(&lock);
    int input_rc = ws_capture_discard();
    int output_rc = ws_output_reset(0);
    int transport_rc = close_transport();
    if (!cleanup_error) cleanup_error = input_rc ? input_rc : (output_rc ? output_rc : transport_rc);
    if (!cleanup_error) ws_win_media_clear_error();
    return cleanup_error;
}

int ws_dialog_input(void *ctx, const ai_input_t *input, uint32_t epoch, bool interrupt) {
    (void)ctx;
    if (!manual) return 0;
    if (input->action == AI_RELEASE) {
        if (!held || epoch != round) return 0;
        held = false;
        int rc = ws_capture_end(epoch);
        if (!rc) {
            upload.stage = APPEND_PENDING;
            upload.round = epoch;
            upload.token = 0;
            upload.delay = 0;
            upload.size = upload.bytes = 0;
            upload.frames = upload.rejections = 0;
        }
        return rc;
    }
    if (input->action == AI_CANCEL) {
        if (epoch != round) return 0;
        held = false;
        EnterCriticalSection(&lock);
        bool submitted = reply_round != 0;
        bool uploading = upload.stage != UPLOAD_IDLE;
        /* Revoke callbacks before clearing playback. A partially sent input
         * may also have bytes left in this engine's remote buffer. */
        if (phase != CLOSED && phase != BROKEN && (submitted || upload.token))
            retire_transport(false);
        clear_upload();
        int output_rc = submitted ? ws_output_reset(round) : 0;
        int rc = ws_capture_discard();
        if (!rc) rc = output_rc;
        if (!rc && phase != CLOSED && phase != BROKEN && (submitted || uploading))
            post(AI_HEARING, 0, round);
        LeaveCriticalSection(&lock);
        return rc;
    }

    EnterCriticalSection(&lock);
    if (phase == BROKEN) {
        LeaveCriticalSection(&lock);
        return 0; /* A session error is already queued. */
    }
    bool cut = interrupt || reply == PLAYING || reply == DRAINING;
    if (cut || reply_round || upload.token) {
        /* Each PTT engine can submit only one turn. Even a finished reply can
         * have late callbacks, and the SDK exposes no response ID or fence. */
        retire_transport(cut);
    }
    clear_upload();
    round = epoch;
    reply = QUIET;
    int rc = ws_output_reset(round);
    if (!rc) rc = ws_capture_begin(round, input->press);
    held = !rc;
    LeaveCriticalSection(&lock);
    return rc;
}

static int replace(uint32_t now) {
    replace_transport = false;
    replacement_started = now;
    int interrupt_rc = interrupt_transport ? convai_interrupt(engine) : 0;
    interrupt_transport = false;
    cleanup_error = close_transport();
    if (cleanup_error) return cleanup_error;
    if (interrupt_rc) printf("[ai_cloud] Windows SDK interrupt failed (%d), retired old transport\n", interrupt_rc);
    return open_transport();
}

static int arm_transport(void) {
    EnterCriticalSection(&lock);
    int rc = 0;
    if (phase == ARMING) {
        if (!manual) rc = ws_capture_begin(0, 0);
        if (!rc) {
            phase = READY;
            rotating = false;
            if (!connected_posted) {
                connected_posted = true;
                post(AI_CONNECTED, 0, 0);
            }
        }
    }
    LeaveCriticalSection(&lock);
    return rc;
}

static int send_audio(const uint8_t *data, size_t size, int commit) {
    const convai_audio_frame_info_t info = {
        .data_type = CONVAI_AUDIO_DATA_TYPE_G711A, .commit = commit
    };
    return convai_send_audio(engine, data, size, &info);
}

static int pump_auto_input(void) {
    for (unsigned i = 0; i < SEND_BUDGET; ++i) {
        uint8_t audio[320];
        EnterCriticalSection(&lock);
        bool ready = phase == READY;
        LeaveCriticalSection(&lock);
        if (!ready) break;

        int size = ws_capture_read(round, audio, sizeof(audio));
        if (size < 0) return CLOUD_SEND_FAILED;
        if (!size) break;
        if (send_audio(audio, (size_t)size, 0)) return CLOUD_SEND_FAILED;
    }
    return 0;
}

static const char *upload_step(void) {
    if (upload.stage == COMMIT_PENDING) return "input_audio_buffer.commit";
    if (upload.stage == RESPONSE_PENDING) return "response.create";
    return "input_audio_buffer.append";
}

static int upload_error(const char *reason, int sdk_rc, uint32_t now) {
    printf("[ai_cloud] Windows PTT %s %s sdk_rc=%d frames=%u bytes=%zu rejected=%u elapsed_ms=%lu\n",
           upload_step(), reason, sdk_rc, upload.frames, upload.bytes, upload.rejections,
           (unsigned long)(now - upload.started));
    return upload.stage == RESPONSE_PENDING ? CLOUD_RESPONSE_FAILED : CLOUD_SEND_FAILED;
}

/* The fixed Windows SDK atomically enqueues a whole WS frame, or rejects
 * it before enqueueing. Both audio and message sends map transport failures
 * to CONVAI_ERR_NETWORK, including errors other than queue pressure. Retry
 * only this code, only on the current turn and within the owner deadlines. */
static int defer_upload(uint32_t now, int rc) {
    if (rc != CONVAI_ERR_NETWORK) return upload_error("failed", rc, now);
    if (!upload.rejections++)
        printf("[ai_cloud] Windows PTT %s deferred sdk_rc=%d frames=%u bytes=%zu\n",
               upload_step(), rc, upload.frames, upload.bytes);
    upload.last_attempt = now;
    if (!upload.delay) {
        upload.stalled = now;
        upload.delay = SEND_RETRY_FIRST_MS;
    } else if (upload.delay < SEND_RETRY_MAX_MS) {
        upload.delay *= 2;
    }
    return 0;
}

/* The fixed SDK queues synchronously without waiting for WebSocket I/O.
 * Hold lock for one action so disconnection cannot race send admission, and
 * the first response callback can observe AWAITING_REPLY only after success. */
static int send_manual_step(uint32_t now) {
    static const char create[] = "{\"type\":\"response.create\"}";
    int result = 0;
    EnterCriticalSection(&lock);
    if (phase != READY || upload.round != round || (upload.token && upload.token != token)) {
        clear_upload();
        goto done;
    }
    if (!upload.token) {
        upload.token = token;
        upload.started = now;
    }
    if ((uint32_t)(now - upload.started) >= SEND_TURN_TIMEOUT_MS ||
        (upload.delay && (uint32_t)(now - upload.stalled) >= SEND_STALL_TIMEOUT_MS)) {
        result = upload_error("timed out", upload.delay ? CONVAI_ERR_NETWORK : 0, now);
        goto done;
    }
    if (upload.delay && (uint32_t)(now - upload.last_attempt) < upload.delay) goto done;

    if (upload.stage == APPEND_PENDING && !upload.size) {
        int size = ws_capture_read(round, upload.frame, sizeof(upload.frame));
        if (size < 0) {
            result = CLOUD_SEND_FAILED;
            goto done;
        }
        upload.size = (size_t)size;
        if (!size) {
            if (!upload.frames) {
                post(AI_HEARING, 0, round);
                clear_upload();
                goto done;
            }
            upload.stage = COMMIT_PENDING;
        }
    }

    int rc;
    if (upload.stage == APPEND_PENDING) {
        rc = send_audio(upload.frame, upload.size, 0);
    } else if (upload.stage == COMMIT_PENDING) {
        rc = send_audio(NULL, 0, 1);
    } else {
        /* commit=1 only commits the input. With VAD off, explicitly request
         * a reply on the same ordered WebSocket after commit is accepted. */
        rc = convai_send_message(engine, create, sizeof(create) - 1, NULL);
    }
    if (phase != READY) {
        clear_upload();
        goto done;
    }
    if (rc) {
        result = defer_upload(now, rc);
        goto done;
    }

    upload.delay = 0;
    if (upload.stage == APPEND_PENDING) {
        upload.bytes += upload.size;
        ++upload.frames;
        upload.size = 0;
        result = 1;
    } else if (upload.stage == COMMIT_PENDING) {
        printf("[ai_cloud] Windows input_audio_buffer.commit rc=0\n");
        upload.stage = RESPONSE_PENDING;
        result = 1;
    } else {
        reply_round = round;
        reply = AWAITING_REPLY;
        printf("[ai_cloud] Windows response.create rc=0 frames=%u bytes=%zu rejected=%u elapsed_ms=%lu\n",
               upload.frames, upload.bytes, upload.rejections, (unsigned long)(now - upload.started));
        clear_upload();
    }
done:
    LeaveCriticalSection(&lock);
    return result;
}

static int pump_manual_input(uint32_t now) {
    for (unsigned i = 0; i < SEND_BUDGET; ++i) {
        int rc = send_manual_step(now);
        if (rc <= 0) return rc;
    }
    return 0;
}

void ws_dialog_poll(uint32_t now) {
    int rc = ws_win_media_error();
    if (!rc && replace_transport) rc = replace(now);
    EnterCriticalSection(&lock);
    enum transport_phase stage = phase;
    if (stage == BROKEN) clear_upload();
    if (stage == NEED_UPDATE) phase = UPDATING;
    if (stage == READY && reply == DRAINING && ws_output_drained(reply_round)) {
        reply = manual ? DRAINED : QUIET;
        post(AI_TURN_FINISHED, 0, reply_round);
    }
    LeaveCriticalSection(&lock);

    if (!rc && stage == NEED_UPDATE) {
        /* The SDK wraps the session body when encoding session.update. */
        static const char vad_off[] = "{\"audio\":{\"input\":{\"turn_detection\":null}}}";
        if (convai_update(engine, vad_off)) rc = CLOUD_UPDATE_FAILED;
    } else if (!rc && stage == ARMING) rc = arm_transport();
    else if (!rc && stage == READY) {
        if (!manual) rc = pump_auto_input();
        else if (upload.stage != UPLOAD_IDLE) rc = pump_manual_input(now);
    }
    if (!rc && rotating && (uint32_t)(now - replacement_started) >= 30000u)
        rc = CLOUD_INTERRUPT_FAILED;
    if (rc) {
        EnterCriticalSection(&lock);
        clear_upload();
        fail(AI_FAILED, rc);
        LeaveCriticalSection(&lock);
    }
}