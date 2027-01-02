/* Exercise the firmware ingestion path with delayed radio records. */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "svc_gatt.h"
#include "rid_link.h"
#include "scan_table.h"

static bool ready = true, accept = true;
static unsigned cancels;
static uint8_t last_op, last_arg[8];
bool coproc_is_up(void)
{
    return ready;
}
void svc_scan_poll(uint32_t now_ms)
{
    (void)now_ms;
}
bool svc_scan_link_request(uint8_t op, const void *arg, size_t len)
{
    last_op = op;
    assert(len <= sizeof last_arg);
    memcpy(last_arg, arg, len);
    if (op == RID_LINK_REQ_GATT_CANCEL) {
        cancels++;
        assert(last_arg[0] == 0);
    }
    return accept;
}

int main(void)
{
    const uint8_t a[6] = {1, 2, 3, 4, 5, 6}, b[6] = {6, 5, 4, 3, 2, 1};
    ready = false;
    assert(!svc_gatt_available());
    ready = true;
    svc_gatt_request(a, SCAN_ADDR_RANDOM_STATIC);
    assert(last_op == RID_LINK_REQ_GATT_CONNECT && last_arg[1] == 1);
    assert(!memcmp(last_arg + 2, a, 6));
    rid_link_gatt_t old = {.seq = (uint8_t)svc_gatt_seq(), .kind = RID_LINK_GATT_SVC, .len = 4};
    memcpy(old.text, "180A", 4);
    svc_gatt_ingest(&old);
    assert(svc_gatt_result()->svc_count == 1);
    svc_gatt_discard();
    assert(cancels == 1 && svc_gatt_result()->state == GATT_IDLE);
    svc_gatt_ingest(&old);
    assert(svc_gatt_result()->svc_count == 0);
    svc_gatt_request(b, SCAN_ADDR_PUBLIC);
    assert(last_arg[1] == 0 && !memcmp(last_arg + 2, b, 6));
    svc_gatt_ingest(&old);
    assert(svc_gatt_result()->svc_count == 0);
    rid_link_gatt_t current = old;
    current.seq = (uint8_t)svc_gatt_seq();
    svc_gatt_ingest(&current);
    assert(svc_gatt_result()->svc_count == 1);
    svc_gatt_cancel();
    current.seq = (uint8_t)svc_gatt_seq();
    svc_gatt_ingest(&current);
    assert(svc_gatt_result()->state == GATT_CANCELLED);
    assert(svc_gatt_result()->svc_count == 1);
    svc_gatt_discard();
    svc_gatt_request(a, SCAN_ADDR_PUBLIC);
    svc_gatt_poll(1000);
    svc_gatt_poll(14000);
    assert(svc_gatt_result()->state == GATT_FAILED);
    assert(svc_gatt_result()->err == GATT_ERR_TIMEOUT && !svc_gatt_busy());
    assert(last_op == RID_LINK_REQ_GATT_CANCEL);

    /* A live value: after a walk, over a link of its own, and back to the walk. */
    svc_gatt_request(a, SCAN_ADDR_PUBLIC);
    rid_link_gatt_t r = {.seq = (uint8_t)svc_gatt_seq(), .kind = RID_LINK_GATT_SVC, .len = 4};
    memcpy(r.text, "180D", 4);
    svc_gatt_ingest(&r);
    r.kind = RID_LINK_GATT_CHR;
    r.props = RID_LINK_GATT_PROP_NOTIFY;
    memcpy(r.text, "2A37", 4);
    svc_gatt_ingest(&r);
    svc_gatt_live("2A37");
    assert(last_op == RID_LINK_REQ_GATT_CONNECT); /* not while the walk runs */
    r = (rid_link_gatt_t){.seq = r.seq, .kind = RID_LINK_GATT_STATE, .a = GATT_DONE};
    svc_gatt_ingest(&r);
    svc_gatt_poll(20000);
    assert(!svc_gatt_busy());
    const uint8_t walk = (uint8_t)svc_gatt_seq();
    svc_gatt_live("2A37");
    const gatt_result_t *g = svc_gatt_result();
    assert(last_op == RID_LINK_REQ_GATT_LIVE && !memcmp(last_arg + 1, "2A37", 4));
    assert(last_arg[0] != walk && last_arg[0] == (uint8_t)svc_gatt_seq());
    assert(g->state == GATT_CONNECTING && g->chr_count == 1 && svc_gatt_busy());
    r = (rid_link_gatt_t){.seq = last_arg[0], .kind = RID_LINK_GATT_STATE, .a = GATT_LIVE};
    svc_gatt_ingest(&r);
    rid_link_gatt_t v = {.seq = last_arg[0], .kind = RID_LINK_GATT_LIVE, .len = 4};
    memcpy(v.text, "0048", 4);
    svc_gatt_ingest(&v);
    assert(g->state == GATT_LIVE && g->live_updates == 1);
    assert(g->live_len == 2 && g->live_data[0] == 0 && g->live_data[1] == 0x48);
    svc_gatt_poll(30000);
    svc_gatt_poll(90000);
    assert(g->state == GATT_LIVE); /* a quiet sensor is not a lost one */
    r = (rid_link_gatt_t){
        .seq = last_arg[0], .kind = RID_LINK_GATT_STATE, .a = GATT_FAILED, .b = GATT_ERR_DROPPED};
    svc_gatt_ingest(&r);
    svc_gatt_poll(91000);
    assert(g->state == GATT_FAILED && g->err == GATT_ERR_DROPPED && g->live_len == 2 && !svc_gatt_busy());
    svc_gatt_live("2A37"); /* again */
    assert(g->state == GATT_CONNECTING && g->err == GATT_ERR_NONE && g->live_len == 2);
    svc_gatt_poll(92000);
    svc_gatt_poll(105000);
    assert(g->state == GATT_FAILED && g->err == GATT_ERR_TIMEOUT && g->live_uuid[0]);
    svc_gatt_live("2A37");
    svc_gatt_live_stop();
    assert(last_op == RID_LINK_REQ_GATT_CANCEL && g->state == GATT_DONE && g->chr_count == 1);
    assert(g->err == GATT_ERR_NONE && !g->live_uuid[0] && !svc_gatt_busy());
    ready = true;

    accept = false;
    svc_gatt_request(b, SCAN_ADDR_PUBLIC);
    assert(svc_gatt_result()->state == GATT_FAILED && !svc_gatt_busy());
    puts("svc_gatt firmware ingestion: all pass");
    return 0;
}
