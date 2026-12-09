#ifndef AI_SCREEN_H
#define AI_SCREEN_H
#include "ai_app.h"
#include <stdio.h>

/* Shared presentation contract; renderers may use LVGL or native widgets. */
enum {
    AI_SCREEN_WIDTH = 320, AI_SCREEN_HEIGHT = 240,
    AI_SCREEN_LEFT = 16, AI_SCREEN_TEXT_WIDTH = 288,
    AI_SCREEN_TITLE_Y = 12, AI_SCREEN_STATE_Y = 44, AI_SCREEN_NETWORK_Y = 76,
    AI_SCREEN_BUTTON_Y = 165, AI_SCREEN_BUTTON_HEIGHT = 52,
    AI_SCREEN_TOGGLE_WIDTH = 174, AI_SCREEN_WIFI_X = 206, AI_SCREEN_WIFI_WIDTH = 98
};
#define AI_SCREEN_BACKGROUND 0x15202b
#define AI_SCREEN_FOREGROUND 0xf2f5f7
#define AI_SCREEN_START "Start"
#define AI_SCREEN_STOP "Stop"
#define AI_SCREEN_WIFI "Wi-Fi"
static inline bool ai_screen_view_changed(const ai_view_t *before, const ai_view_t *after) {
    return before->state != after->state || before->network_up != after->network_up ||
           before->active != after->active || before->error != after->error ||
           before->session != after->session || before->capture_running != after->capture_running ||
           before->playback_running != after->playback_running || before->retrying != after->retrying;
}

static inline void ai_screen_status(const ai_view_t *view, char *text, size_t size) {
    if (view->error) {
#if defined(AI_DIALOG_AUTO) || defined(AI_DIALOG_PUSH_TO_TALK)
        snprintf(text, size, "Error %d%s", view->error, view->retrying ? " - retrying" : "");
#else
        snprintf(text, size, "Error %d - tap Start to retry", view->error);
#endif
        return;
    }
    const char *status = ai_state_name(view->state);
#ifdef AI_DIALOG_PUSH_TO_TALK
    if (view->active) {
        switch (view->state) {
        case AI_LISTENING: status = view->capture_running ? "Listening..." : "Connected - hold Start"; break;
        case AI_THINKING: status = "Processing..."; break;
        case AI_SPEAKING: status = view->playback_running ? "Speaking..." : "Processing..."; break;
        default: break;
        }
    }
#endif
    snprintf(text, size, "%s", status);
}
#endif