#ifndef TEZHIP_SESSION_H
#define TEZHIP_SESSION_H
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
typedef struct tezhip_session tezhip_session;
typedef struct { uint64_t context, sequence; uint32_t slot; uint32_t reserved; } tezhip_token;
enum tezhip_status { TEZHIP_COMPLETE, TEZHIP_PENDING, TEZHIP_INVALID, TEZHIP_BUSY, TEZHIP_FAILED };
/* Host adapter only. Access to each session is serialized. Callbacks run on
 * that caller and must not re-enter the session. The native work owns every
 * object the GPU can touch and never borrows guest memory.
 * submit returns COMPLETE on successful enqueue. poll returns PENDING until
 * native retirement, then COMPLETE or FAILED. release drops retired storage.
 * Ownership passes to the session only when submit succeeds. */
typedef struct {
    void *owner;
    int32_t (*submit)(void *);
    int32_t (*poll)(void *);
    void (*release)(void *);
} tezhip_work;
int32_t tezhip_session_open_v1(uint32_t capacity, tezhip_session **out);
int32_t tezhip_session_submit_v1(tezhip_session *, const tezhip_work *, tezhip_token *out);
int32_t tezhip_session_poll_v1(tezhip_session *, const tezhip_token *);
int32_t tezhip_session_release_v1(tezhip_session *, const tezhip_token *);
/* Reset immediately invalidates delivery tokens. Maintain polls cancelled work
 * for retirement. Close returns BUSY while the session still owns any work. */
void tezhip_session_reset_v1(tezhip_session *);
int32_t tezhip_session_maintain_v1(tezhip_session *);
int32_t tezhip_session_close_v1(tezhip_session *);
#ifdef __cplusplus
}
#endif
#endif
