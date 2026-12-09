#include "ai_controller.h"
#include "ai_screen.h"
#include <assert.h>
#include <stdint.h>
#include <string.h>

static ai_controller_t controller;
static struct {
    uint32_t now, cleanup_time;
    unsigned starts, stops, inputs, renders;
    int prepare_error, start_error, stop_error;
    bool clock, active;
    ai_view_t view;
} host;

static bool ready(void *ctx) { (void)ctx; return host.clock; }
static uint32_t clock_ms(void *ctx) { (void)ctx; return host.now; }
static int prepare(void *ctx) {
    (void)ctx;
    assert(host.clock && !host.active);
    return host.prepare_error;
}
static int start(void *ctx, uint32_t session) {
    (void)ctx;
    assert(session && !host.active);
    assert(host.view.state == AI_CONNECTING && host.view.session == session);
    ++host.starts;
    host.active = true;
    return host.start_error;
}
static int stop(void *ctx) {
    (void)ctx;
    assert(host.active && !controller.app.view.active && !controller.app.view.session);
    ++host.stops;
    host.now += host.cleanup_time;
    host.active = false;
    return host.stop_error;
}
static void render(void *ctx, const ai_view_t *view) {
    (void)ctx;
    host.view = *view;
    ++host.renders;
}
#ifdef AI_DIALOG_PUSH_TO_TALK
static int input(void *ctx, const ai_input_t *key, uint32_t round, bool interrupt) {
    (void)ctx;
    assert(key->session == host.view.session && round != 0 && !interrupt);
    ++host.inputs;
    return 0;
}
#endif
static void init(void) {
    memset(&host, 0, sizeof(host));
    host.clock = true;
    const ai_controller_ops_t ops = {
        .session = {.start = start, .stop = stop, .render = render},
        .time_ready = ready, .prepare = prepare, .automatic = true, .monotonic = clock_ms,
#ifdef AI_DIALOG_PUSH_TO_TALK
        .input = input
#endif
    };
    assert(!ai_controller_init(&controller, &ops));
}
static void network(bool online) { ai_controller_network(&controller, online, host.now); }
static void tick(uint32_t now) {
    host.now = now;
    ai_controller_tick(&controller, host.now);
}
static void event(ai_event_type_t type, uint32_t session, int error) {
    ai_message_t message = {.kind = AI_MESSAGE_EVENT, .data.event = {type, session, error}};
    ai_controller_receive(&controller, &message, host.now);
}
static void key(ai_input_action_t action, uint32_t session) {
    ai_message_t message = {.kind = AI_MESSAGE_INPUT,
        .data.input = {.action = action, .session = session, .press = 7}};
    ai_controller_receive(&controller, &message, host.now);
}
static void first_connection(void) {
    for (unsigned online_at_boot = 0; online_at_boot < 2; ++online_at_boot) {
        init();
        if (!online_at_boot) {
            network(false);
            tick(1000);
            assert(host.view.state == AI_OFFLINE && !host.starts);
        }
        network(true);
        uint32_t session = host.view.session;
        assert(host.starts == 1 && host.view.state == AI_CONNECTING);
        key(AI_PRESS, session);
        event(AI_CONNECTED, session, 0);
        key(AI_RELEASE, session);
        assert(!host.inputs && host.view.state == AI_LISTENING);
        assert(ai_controller_command(&controller, AI_COMMAND_TOGGLE, host.now));
        assert(ai_controller_command(&controller, AI_COMMAND_STOP, host.now));
        assert(ai_controller_command(&controller, AI_COMMAND_START, host.now));
        key(AI_PRESS, session);
        key(AI_RELEASE, session);
#ifdef AI_DIALOG_PUSH_TO_TALK
        assert(host.inputs == 2);
#else
        assert(!host.inputs);
#endif
        assert(host.view.session == session && host.active && !host.stops);
    }
}
static void offline_recovery(void) {
    init();
    network(true);
    uint32_t first = host.view.session;
    event(AI_CONNECTED, first, 0);
    network(false);
    assert(host.stops == 1 && !host.view.active && host.view.state == AI_OFFLINE);
    tick(90000);
    assert(host.starts == 1);
    network(true);
    assert(host.starts == 2 && host.view.state == AI_CONNECTING && host.view.session != first);
    event(AI_CONNECTED, host.view.session, 0);
    host.stop_error = -77;
    network(false);
    assert(host.stops == 2 && !host.view.active && host.view.state == AI_ERROR && host.view.error == -77);
    network(true);
    tick(180000);
    assert(host.starts == 2 && host.view.state == AI_ERROR);
}
static void stale_session(void) {
    init();
    network(true);
    uint32_t old = host.view.session;
    event(AI_CONNECTED, old, 0);
    network(false);
    unsigned before = host.renders;
    event(AI_ANSWERING, old, 0);
    event(AI_FAILED, old, -40);
    assert(host.view.state == AI_OFFLINE && !host.view.active && host.renders == before);
    network(true);
    uint32_t fresh = host.view.session;
    before = host.renders;
    event(AI_ANSWERING, old, 0);
    event(AI_DISCONNECTED, old, -41);
    event(AI_FAILED, old, -40);
    assert(host.view.state == AI_CONNECTING && host.view.session == fresh && host.renders == before);
    event(AI_CONNECTED, fresh, 0);
    event(AI_ANSWERING, fresh, 0);
    assert(host.view.state == AI_SPEAKING);
}
static void failed_with(int reason) {
    assert(host.view.state == AI_ERROR && !host.view.active && !host.view.session &&
           host.view.error == reason && !host.active);
}
static void failure_timeout(void) {
    init();
    host.clock = false;
    network(true);
    failed_with(-8);
    assert(!host.starts && !host.stops);
    char text[80];
    ai_screen_status(&host.view, text, sizeof(text));
    assert(!strcmp(text, "Error -8"));
    unsigned before = host.renders;
    tick(10);
    assert(host.renders == before);
    host.clock = true;
    tick(11);
    assert(host.starts == 1 && host.view.state == AI_CONNECTING);
    network(false);
    host.prepare_error = -71;
    network(true);
    failed_with(-71);
    assert(host.starts == 1);
    network(false);
    host.prepare_error = 0;
    host.start_error = -20;
    network(true);
    failed_with(-20);
    assert(host.stops == 2);
    for (unsigned i = 0; i < 2; ++i) {
        init();
        network(true);
        event(AI_CONNECTED, host.view.session, 0);
        event(i ? AI_FAILED : AI_DISCONNECTED, host.view.session, -21 - (int)i);
        failed_with(-21 - (int)i);
        assert(host.stops == 1);
    }
    for (unsigned i = 0; i < 2; ++i) {
        init();
        uint32_t since = i ? UINT32_MAX - 1000u : 42u;
        host.now = since;
        network(true);
        tick(since + 29999);
        assert(host.view.state == AI_CONNECTING && host.active);
        tick(since + 30000);
        failed_with(-2);
        assert(host.stops == 1);
    }
}
static void cloud_retry(void) {
    init();
    host.now = UINT32_MAX - 800u;
    network(true);
    event(AI_CONNECTED, host.view.session, 0);
    host.cleanup_time = 750;
    event(AI_FAILED, host.view.session, -22);
    failed_with(-22);
    host.start_error = -20;
    const uint32_t delays[] = {1000, 2000, 4000, 8000, 16000, 30000, 30000};
    for (unsigned i = 0; i < sizeof(delays) / sizeof(*delays); ++i) {
        uint32_t due = host.now + delays[i];
        unsigned count = host.starts;
        tick(due - 1);
        assert(host.starts == count);
        tick(due);
        assert(host.starts == count + 1 && host.stops == host.starts);
        failed_with(-20);
    }
    host.start_error = 0;
    tick(host.now + 30000);
    uint32_t since = host.now;
    assert(host.view.state == AI_CONNECTING);
    tick(since + 29999);
    assert(host.view.state == AI_CONNECTING);
    tick(since + 30000);
    failed_with(-2);
    tick(host.now + 30000);
    event(AI_CONNECTED, host.view.session, 0);
    event(AI_DISCONNECTED, host.view.session, -21);
    uint32_t due = host.now + 1000;
    unsigned count = host.starts;
    tick(due - 1);
    assert(host.starts == count);
    tick(due);
    assert(host.starts == count + 1);
    event(AI_DISCONNECTED, host.view.session, -21);
    network(false);
    count = host.starts;
    tick(host.now + 60000);
    assert(host.starts == count && host.view.state == AI_OFFLINE);
    network(true);
    assert(host.starts == count + 1);

    init();
    network(true);
    event(AI_CONNECTED, host.view.session, 0);
    host.stop_error = -77;
    event(AI_FAILED, host.view.session, -22);
    failed_with(-22);
    tick(60000);
    assert(host.starts == 1 && host.stops == 1 && controller.app.cleanup_error == -77);
}

int main(int argc, char **argv) {
    assert(argc == 2);
    if (!strcmp(argv[1], "first")) first_connection();
    else if (!strcmp(argv[1], "offline")) offline_recovery();
    else if (!strcmp(argv[1], "stale")) stale_session();
    else if (!strcmp(argv[1], "failure")) failure_timeout();
    else if (!strcmp(argv[1], "retry")) cloud_retry();
    else assert(false);
}