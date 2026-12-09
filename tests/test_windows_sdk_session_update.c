#include "cJSON.h"
#include <assert.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

/* Internal symbol used by convai_update in the fixed Windows SDK 26.8.0.
 * The test fixture supplies the application's input without starting an engine. */
int convai_protocol_encode_session_update_raw(void *protocol, const cJSON *session,
    char *out, size_t capacity, size_t *length);

/* Host support for the linked SDK encoder and its protocol helpers. */
uintptr_t __stack_chk_guard = (uintptr_t)0x5A17C0DE;
void __stack_chk_fail(void) { abort(); }
void *convai_malloc(size_t size) { return malloc(size); }
void *convai_calloc(size_t count, size_t size) { return calloc(count, size); }
void convai_free(void *ptr) { free(ptr); }
char *convai_osal_strdup(const char *text) {
    size_t length = strlen(text) + 1;
    char *copy = malloc(length);
    if (copy) memcpy(copy, text, length);
    return copy;
}
int convai_osal_fill_random(void *buffer, size_t length) {
    memset(buffer, 0x5A, length);
    return 0;
}
void convai_platform_log(int level, const char *file, int line, const char *format, ...) {
    (void)level; (void)file; (void)line; (void)format;
}

void check_encoded_session_update(const char *json) {
    cJSON *body = cJSON_Parse(json);
    assert(cJSON_IsObject(body));
    char wire[1024] = {0};
    size_t length = 0;
    int rc = convai_protocol_encode_session_update_raw(NULL, body, wire, sizeof(wire), &length);
    cJSON_Delete(body);
    assert(rc == 0 && length > 0 && length < sizeof(wire) && length == strlen(wire));

    cJSON *event = cJSON_Parse(wire);
    assert(cJSON_IsObject(event));
    const cJSON *type = cJSON_GetObjectItemCaseSensitive(event, "type");
    assert(cJSON_IsString(type) && !strcmp(type->valuestring, "session.update"));
    const cJSON *session = cJSON_GetObjectItemCaseSensitive(event, "session");
    assert(cJSON_IsObject(session));
    assert(!cJSON_GetObjectItemCaseSensitive(session, "session"));
    const cJSON *audio = cJSON_GetObjectItemCaseSensitive(session, "audio");
    const cJSON *input = cJSON_GetObjectItemCaseSensitive(audio, "input");
    const cJSON *turn = cJSON_GetObjectItemCaseSensitive(input, "turn_detection");
    assert(turn && cJSON_IsNull(turn));
    cJSON_Delete(event);
}