/* Directed queries share the production queue and radio policy. Only a matching
 * data response completes a query; an ACK only confirms transport. */
#define QUERY_COOLDOWN_US (60LL * 1000000LL)
#define QUERY_TIMEOUT_US  (30LL * 1000000LL)

/* Promote the retained RF outcome under the same service lock used to consume
 * it. A fast reply cannot fall between PHY consumption and supervisor state. */
static void route_tx_outcome_locked(unsigned slot, const mesh_access_job_t *result)
{
    if (!result->transmitted) {
        return;
    }
    const uint32_t id = s_flight[slot].header.id;
    mesh_router_transmitted(&s_router, id, (uint32_t)(esp_timer_get_time() / 1000000LL));
    const txq_item_t *it = &s_flight[slot].item;
    if (it->query && !it->query_reply && result->state == MESH_ACCESS_SENT) {
        svc_mesh_query_t *q = &s_queries[it->query_kind];
        if (q->request_id == id && q->state == SVC_MESH_QUERY_QUEUED) {
            q->state = SVC_MESH_QUERY_WAITING;
            q->revision = ++s_query_revision;
            s_query_deadline[it->query_kind] = esp_timer_get_time() + QUERY_TIMEOUT_US;
        }
    }
}

/* The PHY receive task can see a peer reply before the supervisor consumes
 * TX_DONE. Observe the retained outcome without consuming it. */
static void route_rx_ready_locked(uint32_t request_id)
{
    if (!request_id) {
        return;
    }
    for (unsigned i = 0; i < MESH_ACCESS_SLOTS; i++) {
        if (!s_flight[i].token || s_flight[i].header.id != request_id) {
            continue;
        }
        mesh_access_job_t result;
        if (mesh_phy()->result(s_flight[i].token, &result, false)) {
            route_tx_outcome_locked(i, &result);
        }
    }
}

static void query_expire_locked(void)
{
    const int64_t now = esp_timer_get_time();
    for (unsigned k = 0; k < SVC_MESH_QUERY_COUNT; k++) {
        if (s_queries[k].state == SVC_MESH_QUERY_WAITING && s_query_deadline[k] &&
            now >= s_query_deadline[k]) {
            s_queries[k].state = SVC_MESH_QUERY_TIMEOUT;
            s_queries[k].revision = ++s_query_revision;
            mesh_router_forget_route(&s_router, s_queries[k].target);
        }
    }
}

svc_mesh_tx_t svc_mesh_query_start(uint32_t node, svc_mesh_query_kind_t kind)
{
    if ((unsigned)kind >= SVC_MESH_QUERY_COUNT || !node || node == MESH_NODE_BROADCAST ||
        node == s_node_num) {
        return SVC_MESH_TX_NOT_ALLOWED;
    }
    if (!s_configured) {
        return SVC_MESH_TX_NO_RADIO;
    }
    if (!s_channel_n || !s_channels[0].enabled) {
        return SVC_MESH_TX_NO_CHANNEL;
    }
    if (mesh_phy()->airtime_ms() >= mesh_region_duty_limit_ms(s_radio.region)) {
        return SVC_MESH_TX_DUTY_SPENT;
    }
    txq_item_t it = {.query = true, .query_kind = kind, .to = node, .id = esp_random()};
    if (!it.id) {
        it.id = 1;
    }
    if (kind != SVC_MESH_QUERY_POSITION) {
        /* An empty, selected Telemetry oneof is the stock request payload. */
        mesh_pb_writer_t w;
        mesh_pb_writer_init(&w, it.trace_payload, sizeof it.trace_payload);
        mesh_pb_put_bytes(&w, QUERY_VARIANTS[kind], NULL, 0);
        it.trace_payload_len = w.len;
    }
    lock();
    query_expire_locked();
    const int64_t now = esp_timer_get_time();
    /* The cooldown belongs to the kind, not the screen: switching nodes cannot
     * turn a handheld into a broadcast query source. */
    if (s_query_last[kind] && now - s_query_last[kind] < QUERY_COOLDOWN_US) {
        unlock();
        return SVC_MESH_TX_BUSY;
    }
    /* Send our identity before the first directed query. A stock peer needs it
     * to address a PKI response. Reserve room for both before changing state. */
    if (!greeted(node)) {
        if (s_txq_count >= TXQ_SLOTS - 2) {
            unlock();
            return SVC_MESH_TX_BUSY;
        }
        txq_item_t hello = {.nodeinfo = true, .to = node, .id = esp_random()};
        if (txq_push_locked(&hello) != SVC_MESH_TX_OK) {
            unlock();
            return SVC_MESH_TX_BUSY;
        }
        greet_remember(node);
    }
    /* Use PKI when possible, otherwise the primary channel. A query contains
     * no measurements from us and does not enable sharing. */
    it.conv.dm = s_has_key && mesh_nodedb_has_pkc(node);
    it.conv.node = node;
    const svc_mesh_tx_t result = txq_push_locked(&it);
    if (result == SVC_MESH_TX_OK) {
        s_queries[kind] = (svc_mesh_query_t){.state = SVC_MESH_QUERY_QUEUED,
            .target = node,
            .request_id = it.id,
            .revision = ++s_query_revision};
        s_query_last[kind] = now;
        s_query_deadline[kind] = 0;
    }
    unlock();
    return result;
}

void svc_mesh_query_snapshot(uint32_t node, svc_mesh_query_kind_t kind, svc_mesh_query_t *out)
{
    if (!out) {
        return;
    }
    memset(out, 0, sizeof *out);
    if ((unsigned)kind >= SVC_MESH_QUERY_COUNT) {
        return;
    }
    lock();
    query_expire_locked();
    if (s_queries[kind].target == node) {
        *out = s_queries[kind];
    }
    const int64_t left = s_query_last[kind] + QUERY_COOLDOWN_US - esp_timer_get_time();
    if (s_query_last[kind] && left > 0) {
        out->cooldown_s = (uint32_t)((left + 999999) / 1000000);
    }
    unlock();
}

uint32_t svc_mesh_query_revision(void)
{
    lock();
    query_expire_locked();
    const uint32_t result = s_query_revision;
    unlock();
    return result;
}

bool svc_mesh_telemetry_snapshot(uint32_t node, uint8_t variant, mesh_telemetry_report_t *out)
{
    lock();
    const bool found = mesh_telemetry_snapshot(node, variant, out);
    unlock();
    return found;
}

static void query_finished(const txq_item_t *it, bool ok)
{
    if (it->query_reply) {
        return;
    }
    lock();
    svc_mesh_query_t *q = &s_queries[it->query_kind];
    if (q->request_id == it->id && q->target == it->to && q->state == SVC_MESH_QUERY_QUEUED) {
        q->state = ok ? SVC_MESH_QUERY_WAITING : SVC_MESH_QUERY_FAILED;
        q->revision = ++s_query_revision;
        s_query_deadline[it->query_kind] = ok ? esp_timer_get_time() + QUERY_TIMEOUT_US : 0;
    }
    unlock();
}

static void query_received(const mesh_header_t *h, const mesh_data_t *d, int variant, bool valid)
{
    if (!valid || h->to != s_node_num || h->from == s_node_num || h->via_mqtt) {
        return;
    }
    lock();
    route_rx_ready_locked(d->request_id ? d->request_id : d->reply_id);
    query_expire_locked();
    if (d->request_id || d->reply_id) {
        mesh_router_reply(&s_router, h, d->request_id ? d->request_id : d->reply_id,
            (uint32_t)(esp_timer_get_time() / 1000000LL));
    }
    for (unsigned k = 0; k < SVC_MESH_QUERY_COUNT; k++) {
        svc_mesh_query_t *q = &s_queries[k];
        if (q->state != SVC_MESH_QUERY_WAITING || q->target != h->from || q->request_id != d->request_id) {
            continue;
        }
        if ((k == SVC_MESH_QUERY_POSITION && d->portnum != MESH_PORT_POSITION) ||
            (k != SVC_MESH_QUERY_POSITION &&
                (d->portnum != MESH_PORT_TELEMETRY || variant != QUERY_VARIANTS[k]))) {
            continue;
        }
        q->state = SVC_MESH_QUERY_RECEIVED;
        q->revision = ++s_query_revision;
    }
    unlock();
}

static uint8_t position_precision_for_channel(int channel)
{
    if (channel < 0) {
        channel = 0; /* PKI has no channel authorization context. */
    }
    if (!s_position_enabled || channel >= s_channel_n || channel >= MESH_CHANNEL_SLOTS) {
        return 0;
    }
    return mesh_channel_position_precision(&s_channels[channel], s_channels[channel].position_precision);
}

static bool position_item_allowed(const txq_item_t *it)
{
    const uint8_t bits = position_precision_for_channel(it->position_channel);
    return bits && it->precision_bits <= bits &&
           (!it->position || it->position_channel == s_position_channel);
}

static bool query_reply_allowed(const txq_item_t *it)
{
    if (it->query_kind == SVC_MESH_QUERY_POSITION) {
        return position_item_allowed(it) && svc_gnss_recent_fix(5000);
    }
    lock();
    const bool allowed = s_telemetry.enabled && s_telemetry.revision == it->telemetry_revision;
    unlock();
    return allowed;
}

static void query_answer(const mesh_header_t *h, const mesh_msg_t *msg, int kind)
{
    if ((unsigned)kind >= SVC_MESH_QUERY_COUNT || !h->id || !h->from || h->from == s_node_num ||
        h->from == MESH_NODE_BROADCAST || h->to != s_node_num || h->via_mqtt) {
        return;
    }
    if (kind != SVC_MESH_QUERY_POSITION && kind != SVC_MESH_QUERY_DEVICE && kind != SVC_MESH_QUERY_POWER) {
        return;
    }
    lock();
    const int64_t now = esp_timer_get_time();
    const int64_t cooldown = kind == SVC_MESH_QUERY_POSITION ? 3 * QUERY_COOLDOWN_US : QUERY_COOLDOWN_US;
    const bool enabled = kind == SVC_MESH_QUERY_POSITION ? position_precision_for_channel(msg->channel) != 0
                                                         : s_telemetry.enabled;
    if (enabled && s_query_answer_count < 4 &&
        (!s_query_reply_last[kind] || now - s_query_reply_last[kind] >= cooldown)) {
        const unsigned slot = (s_query_answer_head + s_query_answer_count) % 4;
        s_query_answers[slot].header = *h;
        s_query_answers[slot].channel = (int8_t)msg->channel;
        s_query_answers[slot].kind = (uint8_t)kind;
        s_query_answers[slot].hops = mesh_router_reply_hops(h, msg->data.has_bitfield, s_hop_limit);
        s_query_answer_count++;
        s_query_reply_last[kind] = now;
        if (s_kick) {
            xSemaphoreGive(s_kick);
        }
    }
    unlock();
}

/* False: no position to share on that channel, or no fresh fix. */
static bool query_answer_position(txq_item_t *reply, int channel)
{
    const uint8_t bits = position_precision_for_channel(channel);
    if (!bits || !svc_gnss_recent_fix(5000)) {
        return false;
    }
    gnss_state_t fix;
    svc_gnss_state(&fix);
    if (!fix.valid || fix.fix == GNSS_FIX_NONE || !isfinite(fix.lat) || !isfinite(fix.lon) ||
        fabs(fix.lat) > 90 || fabs(fix.lon) > 180) {
        return false;
    }
    reply->precision_bits = bits;
    mesh_pb_writer_t w;
    mesh_pb_writer_init(&w, reply->trace_payload, sizeof reply->trace_payload);
    mesh_pb_put_fixed32(&w, 1, (uint32_t)mesh_position_truncate((int32_t)llround(fix.lat * 1e7), bits));
    mesh_pb_put_fixed32(&w, 2, (uint32_t)mesh_position_truncate((int32_t)llround(fix.lon * 1e7), bits));
    mesh_pb_put_varint(&w, 23, bits);
    if (!mesh_pb_writer_ok(&w)) {
        return false;
    }
    reply->trace_payload_len = w.len;
    return true;
}

/* The metrics the owner shares, out of fields. bat is NULL when it cannot be read. */
static void query_device_metrics(
    mesh_device_metrics_t *m, uint8_t fields, const board_battery_t *bat, int64_t now)
{
    if ((fields & MESH_TELEM_BATTERY) && bat) {
        if (!bat->present && bat->external) {
            m->has_battery = true;
            m->battery_level = 101;
        } else if (bat->present && bat->percent >= 0 && bat->percent <= 100) {
            m->has_battery = true;
            m->battery_level = (uint32_t)bat->percent;
        }
    }
    if ((fields & MESH_TELEM_VOLTAGE) && bat && bat->present && bat->voltage_mv > 0) {
        m->has_voltage = true;
        m->voltage = bat->voltage_mv / 1000.0f;
    }
    if (fields & MESH_TELEM_CHANNEL) {
        m->has_channel_utilization = true;
        m->channel_utilization = mesh_phy()->channel_utilization_pct();
    }
    if (fields & MESH_TELEM_AIRTIME) {
        m->has_air_util_tx = true;
        m->air_util_tx = mesh_phy()->air_util_tx_pct();
    }
    if (fields & MESH_TELEM_UPTIME) {
        m->has_uptime = true;
        m->uptime_seconds = (uint32_t)(now / 1000000LL);
    }
}

/* Device or power metrics. False: telemetry is off, or there is nothing to say. */
static bool query_answer_telemetry(txq_item_t *reply, int kind, int64_t now)
{
    lock();
    const bool enabled = s_telemetry.enabled;
    const uint8_t fields = s_telemetry.fields;
    reply->telemetry_revision = s_telemetry.revision;
    unlock();
    if (!enabled) {
        return false;
    }
    board_battery_t bat;
    const bool have_bat = board_battery_read(&bat);
    const uint32_t wall = (uint32_t)time(NULL);
    const uint32_t valid_time = wall > 1700000000u ? wall : 0;
    if (kind == SVC_MESH_QUERY_POWER) {
        if (!(fields & MESH_TELEM_CURRENT) || !have_bat || !bat.present || bat.current_ma < 0) {
            return false;
        }
        const mesh_power_metrics_t power = {.has_current = true, .current_ma = (float)bat.current_ma};
        reply->trace_payload_len =
            mesh_power_metrics_encode(&power, valid_time, reply->trace_payload, sizeof reply->trace_payload);
    } else {
        mesh_device_metrics_t m = {0};
        query_device_metrics(&m, fields, have_bat ? &bat : NULL, now);
        reply->trace_payload_len =
            mesh_device_metrics_encode(&m, valid_time, reply->trace_payload, sizeof reply->trace_payload);
    }
    return reply->trace_payload_len != 0;
}

static void query_answer_build(const mesh_header_t *h, int channel, int kind, uint8_t hops)
{
    if ((unsigned)kind >= SVC_MESH_QUERY_COUNT || h->from == s_node_num || !h->from ||
        h->from == MESH_NODE_BROADCAST || h->via_mqtt || h->to != s_node_num || !h->id) {
        return;
    }
    /* No environmental/health acquisition exists on this handheld. */
    if (kind != SVC_MESH_QUERY_POSITION && kind != SVC_MESH_QUERY_DEVICE && kind != SVC_MESH_QUERY_POWER) {
        return;
    }
    const int64_t now = esp_timer_get_time();
    txq_item_t reply = {.query = true,
        .query_reply = true,
        .query_kind = (svc_mesh_query_kind_t)kind,
        .to = h->from,
        .id = esp_random(),
        .query_request_id = h->id,
        .trace_reply_hops = hops};
    if (!reply.id) {
        reply.id = 1;
    }
    reply.conv.dm = s_has_key && mesh_nodedb_has_pkc(h->from);
    reply.conv.node = h->from;
    /* Preserve the query's authorization context even when its response uses
     * PKI. A PKI query has no channel context and uses only the primary policy. */
    if (channel >= 0) {
        reply.conv.channel = (uint8_t)channel;
    }
    reply.position_channel = channel >= 0 ? (uint8_t)channel : 0;
    const bool ready = kind == SVC_MESH_QUERY_POSITION ? query_answer_position(&reply, channel)
                                                       : query_answer_telemetry(&reply, kind, now);
    if (!ready) {
        return;
    }
    txq_push(&reply);
}

static void query_answers_tick(void)
{
    lock();
    if (!s_query_answer_count) {
        unlock();
        return;
    }
    const mesh_header_t header = s_query_answers[s_query_answer_head].header;
    const int channel = s_query_answers[s_query_answer_head].channel;
    const int kind = s_query_answers[s_query_answer_head].kind;
    const uint8_t hops = s_query_answers[s_query_answer_head].hops;
    s_query_answer_head = (s_query_answer_head + 1) % 4;
    s_query_answer_count--;
    unlock();
    query_answer_build(&header, channel, kind, hops);
}

#ifdef AETHER_SIM
void svc_mesh_test_hold_query_completion(bool hold)
{
    s_query_test_hold_completion = hold;
}
void svc_mesh_test_expire_queries(void)
{
    lock();
    for (unsigned k = 0; k < SVC_MESH_QUERY_COUNT; k++) {
        if (s_query_deadline[k]) {
            s_query_deadline[k] = esp_timer_get_time() - 1;
        }
        s_query_last[k] = 0;
        s_query_reply_last[k] = 0;
    }
    query_expire_locked();
    unlock();
}
#endif
