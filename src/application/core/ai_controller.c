#include "ai_controller.h"
#include <stdio.h>
#include <string.h>

static int start(void *ctx, uint32_t session) {
    ai_controller_t *c = ctx;
    void *host = c->ops.session.ctx;
    if (c->ops.automatic) return c->ops.session.start(host, session);
    if (!c->ops.time_ready(host)) return -8;
    int rc = c->ops.prepare(host);
    return rc ? rc : c->ops.session.start(host, session);
}
static int stop(void *ctx) {
    ai_controller_t *c = ctx;
    c->press = 0;
    c->round = 0;
    return c->ops.session.stop(c->ops.session.ctx);
}
static void render(void *ctx, const ai_view_t *view) {
    ai_controller_t *c = ctx;
    if (c->ops.session.render) c->ops.session.render(c->ops.session.ctx, view);
}
int ai_controller_init(ai_controller_t *c, const ai_controller_ops_t *ops) {
    if (!c || !ops || !ops->session.start || !ops->session.stop ||
        !ops->time_ready || !ops->prepare) return -1;
    memset(c, 0, sizeof(*c));
    c->ops = *ops;
    ai_app_ops_t app_ops = {.ctx = c, .start = start, .stop = stop, .render = render,
                           .require_cleanup = ops->automatic};
    return ai_app_init(&c->app, &app_ops);
}

static void fail(ai_controller_t *c, int error, uint32_t now) {
    ai_event_t event = {.type = AI_LOCAL_FAILED, .error = error};
    ai_app_dispatch(&c->app, &event, now);
}

static void retry(ai_controller_t *c, uint32_t now) {
    if (c->app.cleanup_error) return;
    c->recovering = c->pending = true;
    c->retry_at = c->ops.monotonic ? c->ops.monotonic(c->ops.session.ctx) : now;
    if (!c->retry_delay) c->retry_delay = 1000;
    else if (c->retry_delay < 16000) c->retry_delay *= 2;
    else c->retry_delay = 30000;
}

static void try_connect(ai_controller_t *c, uint32_t now) {
    if (!c->pending || !c->app.view.network_up || c->app.view.active ||
        c->app.cleanup_error || (uint32_t)(now - c->retry_at) < c->retry_delay) return;
    void *host = c->ops.session.ctx;
    if (!c->ops.time_ready(host)) {
        if (!c->waiting_for_clock) fail(c, -8, now);
        c->waiting_for_clock = true;
        return;
    }
    c->pending = c->waiting_for_clock = false;
    int rc = c->ops.prepare(host);
    if (rc) fail(c, rc, now);
    else {
        ai_event_t event = {.type = AI_START};
        ai_app_dispatch(&c->app, &event, now);
    }
    if (!c->app.view.active && c->recovering) retry(c, now);
}

void ai_controller_network(ai_controller_t *c, bool online, uint32_t now) {
    if (c->app.view.network_up == online) return;
    ai_event_t event = {.type = online ? AI_NETWORK_UP : AI_NETWORK_DOWN};
    ai_app_dispatch(&c->app, &event, now);
    c->description_valid = false;
    if (c->ops.automatic) {
        c->recovering = c->waiting_for_clock = false;
        c->retry_delay = 0;
        c->retry_at = now;
        c->pending = online;
        if (online) try_connect(c, now);
    }
}
int ai_controller_command(ai_controller_t *c, ai_command_t command, uint32_t now) {
    if (c->ops.automatic) return -1;
    ai_event_t event = {0};
    switch (command) {
    case AI_COMMAND_TOGGLE: event.type = AI_TOGGLE; break;
    case AI_COMMAND_START: event.type = AI_START; break;
    case AI_COMMAND_STOP: event.type = AI_STOP; break;
    case AI_COMMAND_PROVISION:
        if (!c->ops.provision) return -1;
        /* Stop/join the session before the backend changes network interfaces. */
        event.type = AI_NETWORK_DOWN;
        ai_app_dispatch(&c->app, &event, now);
        c->ops.provision(c->ops.session.ctx);
        c->description_valid = false;
        return 0;
    default: return -1;
    }
    ai_app_dispatch(&c->app, &event, now);
    return 0;
}

static void receive_input(ai_controller_t *c, const ai_input_t *input, uint32_t now) {
    ai_app_t *app = &c->app;
    if (!c->ops.input || !input->press || input->session != app->view.session ||
        !app->view.active) return;
    bool speaking = app->view.state == AI_SPEAKING;
    if (input->action == AI_PRESS) {
        if (c->press || (!speaking && app->view.state != AI_LISTENING)) return;
        c->press = input->press;
        if (!++c->round) ++c->round;
    } else {
        if (input->press != c->press) return;
        c->press = 0;
    }
    int rc = c->ops.input(c->ops.session.ctx, input, c->round, speaking);
    if (rc) fail(c, rc, now);
    else if (input->action == AI_RELEASE || (input->action == AI_PRESS && speaking)) {
        ai_event_t event = {.type = input->action == AI_RELEASE ? AI_PROCESSING : AI_HEARING,
                            .session = app->session};
        ai_app_dispatch(app, &event, now);
    }
}

void ai_controller_receive(ai_controller_t *c, const ai_message_t *message, uint32_t now) {
    if (!message) return;
    if (message->kind == AI_MESSAGE_COMMAND)
        ai_controller_command(c, message->data.command, now);
    else if (message->kind == AI_MESSAGE_INPUT)
        receive_input(c, &message->data.input, now);
    else if (message->kind == AI_MESSAGE_EVENT) {
        const ai_event_t *event = &message->data.event;
        if (message->round && message->round != c->round) return;
        bool current = c->app.view.active && event->session == c->app.session;
        bool was_connected = current && c->app.view.state != AI_CONNECTING;
        ai_app_dispatch(&c->app, event, now);
        if (!c->ops.automatic || !current) return;
        if (event->type == AI_CONNECTED) {
            c->recovering = false;
            c->retry_delay = 0;
        } else if (event->type == AI_DISCONNECTED ||
                   (event->type == AI_FAILED && (was_connected || c->recovering))) retry(c, now);
    }
}
void ai_controller_overflow(ai_controller_t *c, uint32_t now) {
    c->pending = c->recovering = false;
    fail(c, -9, now);
}
void ai_controller_tick(ai_controller_t *c, uint32_t now) {
    bool active = c->app.view.active;
    ai_app_tick(&c->app, now);
    if (active && !c->app.view.active && c->recovering) retry(c, now);
    if (c->ops.automatic)
        try_connect(c, c->ops.monotonic ? c->ops.monotonic(c->ops.session.ctx) : now);
    if (!c->ops.describe_network || !c->ops.network_text) return;
    if (c->description_valid && (uint32_t)(now - c->description_at) < 500) return;
    c->description_at = now;
    char text[sizeof(c->description)] = {0};
    c->ops.describe_network(c->ops.session.ctx, text, sizeof(text));
    text[sizeof(text) - 1] = 0;
    if (c->app.view.network_up && !c->ops.time_ready(c->ops.session.ctx)) {
        size_t used = strlen(text);
        snprintf(text + used, sizeof(text) - used, "\nSyncing time...");
    }
    if (!c->description_valid || strcmp(text, c->description)) {
        memcpy(c->description, text, sizeof(text));
        c->ops.network_text(c->ops.session.ctx, text);
    }
    c->description_valid = true;
}