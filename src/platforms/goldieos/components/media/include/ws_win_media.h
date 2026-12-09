#ifndef WS_WIN_MEDIA_H
#define WS_WIN_MEDIA_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* The UI latches the physical press and seals or discards at release. Device
 * operations serialize with the media worker. Only the owner uploads input. */
int ws_win_media_init(void);
void ws_win_media_service(void);
uint64_t ws_media_now_us(void);
void ws_capture_press(uint32_t press);
int ws_capture_begin(uint32_t round, uint32_t press);
void ws_capture_signal(uint32_t press, bool cancel);
int ws_capture_end(uint32_t round);
int ws_capture_discard(void);
int ws_capture_read(uint32_t round, uint8_t *audio, size_t capacity);
bool ws_capture_running(uint32_t round);
int ws_output_reset(uint32_t round);
int ws_output_push(uint32_t round, const uint8_t *audio, size_t size);
void ws_output_finish(uint32_t round);
bool ws_output_drained(uint32_t round);
bool ws_output_running(uint32_t round);
int ws_win_media_error(void);
void ws_win_media_clear_error(void);
#endif