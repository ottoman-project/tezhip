#include <tezhip/session.h>
#include <stdio.h>
#define EXPECT(expr) do { if (!(expr)) { fprintf(stderr,"failed at line %d: %s\n",__LINE__,#expr); return 1; } } while (0)
typedef struct { int submissions, polls, releases, status, refuse; } Owner;
static int32_t submit(void *p) { Owner *o=p; ++o->submissions; return o->refuse; }
static int32_t poll(void *p) { Owner *o=p; ++o->polls; return o->status; }
static void release(void *p) { ++((Owner *)p)->releases; }
int main(void) {
    tezhip_session *a,*b;
    EXPECT(tezhip_session_open_v1(1,&a)==0 && tezhip_session_open_v1(1,&b)==0);
    Owner o={.status=TEZHIP_PENDING};
    tezhip_work w={&o,submit,poll,release};
    tezhip_token first,second;
    EXPECT(tezhip_session_submit_v1(a,&w,&first)==0);
    EXPECT(tezhip_session_submit_v1(a,&w,&second)==TEZHIP_BUSY && o.submissions==1);
    EXPECT(tezhip_session_poll_v1(b,&first)==TEZHIP_INVALID);
    EXPECT(tezhip_session_poll_v1(a,&first)==TEZHIP_PENDING && tezhip_session_poll_v1(a,&first)==TEZHIP_PENDING);
    EXPECT(o.submissions==1 && o.polls==2);
    tezhip_session_reset_v1(a);
    EXPECT(tezhip_session_poll_v1(a,&first)==TEZHIP_INVALID);
    EXPECT(tezhip_session_close_v1(a)==TEZHIP_BUSY && tezhip_session_maintain_v1(a)==TEZHIP_PENDING);
    o.status=TEZHIP_COMPLETE;
    EXPECT(tezhip_session_maintain_v1(a)==0 && o.releases==1);
    o.refuse=TEZHIP_FAILED;
    EXPECT(tezhip_session_submit_v1(a,&w,&second)==TEZHIP_FAILED && o.releases==1);
    o.refuse=0;
    EXPECT(tezhip_session_submit_v1(a,&w,&second)==0 && second.sequence!=first.sequence);
    o.status=TEZHIP_FAILED;
    EXPECT(tezhip_session_poll_v1(a,&first)==TEZHIP_INVALID);
    EXPECT(tezhip_session_poll_v1(a,&second)==TEZHIP_FAILED);
    int observations=o.polls;
    EXPECT(tezhip_session_poll_v1(a,&second)==TEZHIP_FAILED && o.polls==observations);
    EXPECT(tezhip_session_release_v1(a,&second)==0 && o.releases==2);
    EXPECT(tezhip_session_release_v1(a,&second)==TEZHIP_INVALID);
    EXPECT(tezhip_session_close_v1(a)==0 && tezhip_session_close_v1(b)==0);
    return 0;
}
