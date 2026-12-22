/* Paging presentation. All of this runs on LVGL's task; the mesh service owns
 * the durable confirmation and the radio. Reading any of these views is inert. */
static mesh_hist_t s_page_ring;
static bool s_page_ringing;
static int64_t s_page_ring_us;
static mesh_conv_t s_page_open_conv;

static void page_note_ref(const mesh_hist_t *m, char out[OS_NOTE_REF_LEN])
{
    snprintf(
        out, OS_NOTE_REF_LEN, "p%08x:%08x:%c", (unsigned)m->conv.node, (unsigned)m->id, m->from ? 'i' : 'o');
}

static void page_drop_notes(const mesh_conv_t *conv)
{
    for (int i = 0; i < mesh_msgs_count(); i++) {
        const mesh_hist_t *m = mesh_msgs_at(i);
        if (!m || !m->paging || !mesh_conv_same(&m->conv, conv)) {
            continue;
        }
        char ref[OS_NOTE_REF_LEN];
        page_note_ref(m, ref);
        os_notify_drop_ref("meshtastic", ref);
    }
}

static void page_open_async(void *unused)
{
    (void)unused;
    if (os_lock_is_locked()) {
        return;
    }
    if (strcmp(os_app_current(), "meshtastic") != 0 || !s_main_root) {
        s_pending_open = s_page_open_conv;
        s_pending_open_set = true;
        os_app_open("meshtastic");
        return;
    }
    s_map_origin = s_wp_map_origin = s_e_map_origin = false;
    os_modal_close();
    while (os_view_depth() > 1) {
        os_view_pop();
    }
    s_sec = SEC_CHATS;
    rebuild(s_main_root);
    s_open = s_page_open_conv;
    const os_view_t view = {.on_create = thread_create};
    os_view_push(&view);
}

static void page_stop(void)
{
    s_page_ringing = false;
    os_ring_clear(OS_RING_PAGING);
}

static const char *page_ring_title(void)
{
    static char who[64];
    if (os_lock_is_locked()) {
        return M(M_APP);
    }
    node_label(s_page_ring.from, who, sizeof who);
    return who;
}

static void page_ring_text(char *big, size_t big_n, char *sub, size_t sub_n)
{
    snprintf(big, big_n, "%s", M(os_lock_is_locked() ? M_PAGE : M_PAGE_REQUEST));
    snprintf(sub, sub_n, "%s", os_lock_is_locked() ? M(M_PAGE_LOCKED) : s_page_ring.text);
}

static void page_ring_detail(char *out, size_t n)
{
    snprintf(out, n, "%s", M(M_PAGE_SILENCE_NOTE));
}

static void page_ring_chip(char *out, size_t n)
{
    snprintf(out, n, "%s", M(M_PAGE));
}
static const char *page_quiet_label(void)
{
    return M(M_ALERT_SILENCE);
}
static const char *page_confirm_label(void)
{
    return M(os_lock_is_locked() ? M_PAGE_UNLOCK : M_PAGE_CONFIRM);
}

static void page_ring_silence(void)
{
    svc_mesh_page_silence(s_page_ring.from, s_page_ring.id);
    page_stop();
}

static void page_ring_confirm(void)
{
    if (os_lock_is_locked()) {
        /* Bring back the lock screen. Unlocking itself never confirms a page;
         * its stored notification takes the user to the explicit chat action. */
        page_ring_silence();
        os_lock_lock();
        return;
    }
    const svc_mesh_tx_t r = svc_mesh_page_confirm(s_page_ring.from, s_page_ring.id);
    s_page_open_conv = s_page_ring.conv;
    page_stop();
    if (r != SVC_MESH_TX_OK) {
        svc_mesh_page_silence(s_page_ring.from, s_page_ring.id);
    }
    lv_async_call(page_open_async, NULL);
}

static const os_ring_desc_t PAGE_RING = {
    .icon = AETHER_SYM_BELL,
    .color = C_ACC,
    .action_color = C_ACC,
    .message = true,
    .title = page_ring_title,
    .text = page_ring_text,
    .detail = page_ring_detail,
    .chip = page_ring_chip,
    .label = {page_quiet_label, page_confirm_label},
    .action = {page_ring_silence, page_ring_confirm},
};

static void page_bubble_confirm_cb(lv_event_t *event)
{
    if (os_lock_is_locked() || !os_power_screen_is_on() || !s_open.dm) {
        return;
    }
    const uint32_t id = (uint32_t)(uintptr_t)lv_event_get_user_data(event);
    const svc_mesh_tx_t r = svc_mesh_page_confirm(s_open.node, id);
    if (r != SVC_MESH_TX_OK) {
        switch (r) {
        case SVC_MESH_TX_NO_RADIO:
            tx_err_set(M(M_TX_NORADIO));
            break;
        case SVC_MESH_TX_UNMESSAGEABLE:
            tx_err_set(M(M_DM_UNMESSAGEABLE));
            break;
        case SVC_MESH_TX_NO_KEY:
            tx_err_set(M(M_DM_WAITKEY));
            break;
        default:
            tx_err_set(M(M_TX_BUSY));
            break;
        }
        return;
    }
    if (s_page_ringing && s_page_ring.from == s_open.node && s_page_ring.id == id) {
        page_stop();
    }
    thread_sync();
}

static void page_ui_tick(lv_timer_t *timer)
{
    (void)timer;
    const uint32_t now = now_s();
    for (int i = 0; i < mesh_msgs_count(); i++) {
        mesh_hist_t *m = mesh_msgs_at(i);
        if (!m || !m->paging) {
            continue;
        }
        const bool late = !m->from && !m->page_confirmed && now >= m->time_s && m->time_s > 1700000000u &&
                          now - m->time_s >= 300u;
        if (m->page_late != late) {
            m->page_late = late;
            mesh_msgs_changed();
        }
        char ref[OS_NOTE_REF_LEN];
        page_note_ref(m, ref);
        if (m->from && m->page_confirmed && m->page_ack_state == MESH_PAGE_ACK_DELIVERED) {
            if (!m->page_notified) {
                os_notify_drop_ref("meshtastic", ref);
                m->page_notified = true;
            }
        } else if (!m->page_notified && (m->from || m->page_confirmed)) {
            char title[OS_NOTE_TITLE_LEN];
            char who[64];
            node_label(m->conv.node, who, sizeof who);
            snprintf(title, sizeof title, M(M_PAGE_FROM), who);
            const bool viewing = thread_visible() && mesh_conv_same(&s_open, &m->conv);
            if (m->from || !viewing) {
                os_notify_post_ref_quiet(
                    "meshtastic", OS_NOTE_ALERT, title, m->from ? m->text : M(M_PAGE_CONFIRMED), ref);
            }
            m->page_notified = true;
        }
    }
    if (s_page_ringing) {
        mesh_hist_t current;
        if (!svc_mesh_page_snapshot(s_page_ring.from, s_page_ring.id, false, &current) ||
            current.page_confirmed || current.page_silenced) {
            page_stop();
        } else if (esp_timer_get_time() - s_page_ring_us >= 60000000LL) {
            page_ring_silence();
        }
    }
    if (!s_page_ringing && svc_mesh_page_next(&s_page_ring)) {
        s_page_ringing = true;
        s_page_ring_us = esp_timer_get_time();
        os_ring_raise(OS_RING_PAGING, &PAGE_RING, true);
    }
}
