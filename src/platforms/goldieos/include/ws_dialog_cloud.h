#ifndef WS_DIALOG_CLOUD_H
#define WS_DIALOG_CLOUD_H
#include "ai_controller.h"

/* Owner-side Windows extension of the ai_cloud lifecycle. */
int ws_dialog_input(void *ctx, const ai_input_t *input, uint32_t round, bool interrupt);
void ws_dialog_poll(uint32_t now);
void ws_post_round(const ai_event_t *event, uint32_t round);
#endif