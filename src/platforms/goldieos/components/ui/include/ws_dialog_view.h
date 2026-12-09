#ifndef WS_DIALOG_VIEW_H
#define WS_DIALOG_VIEW_H

#include "ai_controller.h"
#ifdef AI_DIALOG_PUSH_TO_TALK
#include "ws_win_media.h"
#endif

/* Owner only, after Windows media init. Device facts are scoped to the
 * current round and published alongside the session snapshot. */
static inline ai_view_t ws_dialog_view(const ai_controller_t *controller) {
    ai_view_t view = controller->app.view;
    view.retrying = view.network_up && !view.active && !controller->app.cleanup_error &&
                    controller->recovering && controller->pending;
#ifdef AI_DIALOG_PUSH_TO_TALK
    if (view.active && view.state == AI_LISTENING)
        view.capture_running = ws_capture_running(controller->round);
    if (view.active && view.state == AI_SPEAKING)
        view.playback_running = ws_output_running(controller->round);
#endif
    return view;
}
#endif