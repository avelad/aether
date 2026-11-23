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
    accept = false;
    svc_gatt_request(b, SCAN_ADDR_PUBLIC);
    assert(svc_gatt_result()->state == GATT_FAILED && !svc_gatt_busy());
    puts("svc_gatt firmware ingestion: all pass");
    return 0;
}
