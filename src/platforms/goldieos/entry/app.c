#include "ws_media.h"
#include "ws_ui.h"
#include "ws_app_events.h"
#include "ws_network.h"
#include "ws_config.h"
#include "goldie_osal.h"
#include "runtime.h"
#ifdef PLATFORM_TYPE_WIN
#include "ws_dialog_cloud.h"
#include "ws_dialog_view.h"
#include "ws_win_media.h"
#endif
#include <stdatomic.h>
#include <stdio.h>
extern unsigned int sys_now(void);
static goldie_mutex mailbox;
static ai_message_t events[32];
static unsigned head, count;
static bool overflow;
#ifndef PLATFORM_TYPE_WIN
static atomic_bool time_ready;
#endif

static void enqueue(const ai_message_t *message) {
    goldie_mutex_lock(&mailbox);
    if (count == 32) overflow = true;
    else { events[(head + count) % 32] = *message; ++count; }
    goldie_mutex_unlock(&mailbox);
}
void ws_post(void *ctx, const ai_event_t *event) {
    (void)ctx;
    ai_message_t message = {.kind = AI_MESSAGE_EVENT, .data.event = *event};
    enqueue(&message);
}
void ws_command(ai_command_t command) {
    ai_message_t message = {.kind = AI_MESSAGE_COMMAND, .data.command = command};
    enqueue(&message);
}
#ifdef PLATFORM_TYPE_WIN
void ws_post_round(const ai_event_t *event, uint32_t round) {
    ai_message_t message = {.kind = AI_MESSAGE_EVENT, .round = round, .data.event = *event};
    enqueue(&message);
}
void ws_input(ai_input_action_t action, uint32_t press, uint32_t session) {
    ai_message_t message = {.kind = AI_MESSAGE_INPUT,
        .data.input = {.action = action, .press = press, .session = session, .at_us = ws_media_now_us()}};
    if (action == AI_PRESS) ws_capture_press(press);
    else ws_capture_signal(press, action == AI_CANCEL);
    enqueue(&message);
}
static bool clock_ready(void *ctx) { (void)ctx; return ws_runtime_sync_time() == 0; }
static uint32_t monotonic(void *ctx) { (void)ctx; return sys_now(); }
static void render_dialog(void *ctx, const ai_view_t *view) {
    (void)view;
    ai_view_t snapshot = ws_dialog_view(ctx);
    ws_ui_render(NULL, &snapshot);
}
static int media_task(void *ctx) {
    (void)ctx;
    for (;;) {
        ws_win_media_service();
        goldie_msleep(5);
    }
    return 0;
}
#ifdef AI_DIALOG_PUSH_TO_TALK
static void receive_dialog_message(ai_controller_t *controller, const ai_message_t *message, uint32_t now) {
    ai_state_t before = controller->app.view.state;
    ai_controller_receive(controller, message, now);
    ai_state_t after = controller->app.view.state;
    if (message->kind == AI_MESSAGE_INPUT) {
        printf("[unified] PTT owner action=%d press=%lu held=%lu round=%lu state=%d->%d\n",
               (int)message->data.input.action, (unsigned long)message->data.input.press,
               (unsigned long)controller->press, (unsigned long)controller->round,
               (int)before, (int)after);
    } else if (message->kind == AI_MESSAGE_EVENT && before != after) {
        printf("[unified] PTT owner event=%d round=%lu state=%d->%d\n",
               (int)message->data.event.type, (unsigned long)message->round,
               (int)before, (int)after);
    }
}
#endif
#else
static bool clock_ready(void *ctx) { (void)ctx; return atomic_load(&time_ready); }
#endif
static int prepare(void *ctx) {
    (void)ctx;
    ai_cloud_config_t cfg = {.post = ws_post};
#ifndef PLATFORM_TYPE_WIN
    cfg.media = ws_media_ops();
#endif
    int rc = ws_cloud_config(&cfg);
    return rc ? rc : ai_cloud_init(&cfg);
}
static int start(void *ctx, uint32_t session) {
    (void)ctx;
#ifndef PLATFORM_TYPE_WIN
    ws_media_session(session);
#endif
    return ai_cloud_start(NULL, session);
}
#ifndef AI_UI_NO_PROVISION
static void provision(void *ctx) { (void)ctx; ws_network_provision(); }
#endif
static void describe(void *ctx, char *text, size_t capacity) {
    (void)ctx; ws_network_description(text, capacity);
}
static void network_text(void *ctx, const char *text) { (void)ctx; ws_ui_network(text); }
#ifndef PLATFORM_TYPE_WIN
static int sync_clock(void *ctx) {
    (void)ctx;
    for (;;) {
        if (ws_network_connected() && !atomic_load(&time_ready) && ws_runtime_sync_time() == 0)
            atomic_store(&time_ready, true);
        goldie_msleep(30000);
    }
    return 0;
}
#endif
static void require(int rc, const char *step) {
    if (!rc) return;
    printf("[unified] %s failed: %d\n", step, rc);
    char message[128];
    snprintf(message, sizeof(message), "Initialization failed: %s (%d)", step, rc);
    ws_ui_network(message);
    for (;;) goldie_msleep(1000);
}
static int app_task(void *ctx) {
    (void)ctx;
    goldie_mutex_init(&mailbox);
    ws_runtime_prepare();
#ifndef PLATFORM_TYPE_WIN
    ws_media_prepare();
#endif
    require(ws_ui_init(), "UI");
    require(ws_runtime_init(), "runtime");
#ifdef PLATFORM_TYPE_WIN
    require(ws_win_media_init(), "media");
    require(goldie_thread_create(media_task, NULL, "ai_media", 8192) ? 0 : -1, "media task");
#else
    require(ws_media_init(), "media");
#endif
    require(ws_runtime_sdk_init(), "SDK HAL");
#ifndef PLATFORM_TYPE_WIN
    int config_error = prepare(NULL);
    if (config_error) printf("[unified] Cloud configuration deferred; retry with Start (%d)\n", config_error);
#endif
    ai_controller_t controller;
    ai_controller_ops_t ops = {
        .session = {.start = start, .stop = ai_cloud_stop,
#ifdef PLATFORM_TYPE_WIN
                    .ctx = &controller, .render = render_dialog},
#else
                    .render = ws_ui_render},
#endif
        .time_ready = clock_ready, .prepare = prepare,
#ifdef PLATFORM_TYPE_WIN
        .automatic = true, .monotonic = monotonic,
#ifdef AI_DIALOG_PUSH_TO_TALK
        .input = ws_dialog_input,
#endif
#endif
#ifndef AI_UI_NO_PROVISION
        .provision = provision,
#endif
        .describe_network = describe, .network_text = network_text};
    require(ai_controller_init(&controller, &ops), "application");
    ws_network_enable(true);
    require(ws_network_init(), "network");
#ifndef PLATFORM_TYPE_WIN
    require(goldie_thread_create(sync_clock, NULL, "ai_time", 4096) ? 0 : -1, "time task");
#endif
    for (;;) {
#ifdef PLATFORM_TYPE_WIN
        /* Snapshot the mailbox, then apply the latest network observation
         * before any cloud or input event from that batch. */
        ai_message_t batch[32];
        goldie_mutex_lock(&mailbox);
        bool lost = overflow;
        unsigned size = lost ? 0 : count;
        for (unsigned i = 0; i < size; ++i) batch[i] = events[(head + i) % 32];
        overflow = false;
        count = head = 0;
        goldie_mutex_unlock(&mailbox);
        uint32_t now = sys_now();
        ai_controller_network(&controller, ws_network_connected(), now);
        if (lost) ai_controller_overflow(&controller, now);
        for (unsigned i = 0; i < size; ++i) {
#ifdef AI_DIALOG_PUSH_TO_TALK
            receive_dialog_message(&controller, &batch[i], sys_now());
#else
            ai_controller_receive(&controller, &batch[i], sys_now());
#endif
        }
        now = sys_now();
        ai_controller_tick(&controller, now);
        if (controller.app.view.active) ws_dialog_poll(now);
        /* Devices and retry scheduling can change without a core state event. */
        render_dialog(&controller, &controller.app.view);
        goldie_msleep(5);
#else
        uint32_t now = sys_now();
        ai_controller_network(&controller, ws_network_connected(), now);
        ai_message_t message; bool have = false, lost;
        goldie_mutex_lock(&mailbox);
        lost = overflow;
        if (lost) { overflow = false; count = 0; head = 0; }
        else if (count) { message = events[head]; head = (head + 1) % 32; --count; have = true; }
        goldie_mutex_unlock(&mailbox);
        if (lost) ai_controller_overflow(&controller, now);
        if (have) ai_controller_receive(&controller, &message, now);
        ai_controller_tick(&controller, sys_now());
        goldie_msleep(20);
#endif
    }
    return 0;
}
static void standalone_entry(void) {
    if (!goldie_thread_create(app_task, NULL, "unified_ai", 8192))
        printf("[unified] Cannot create application task\n");
}
GOLDIE_INIT_CALL_(standalone_entry);