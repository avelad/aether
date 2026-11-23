#include "mesh_beacon.h"

/* Inspect actual transmitted frames, excluding independent NodeInfo traffic. */
static int beacon_outgoing(const mesh_config_t *cfg, int start, bool inspect)
{
    int count = 0;
    for (int i = start; i < mesh_phy_fake_sent_count(); i++) {
        size_t len;
        const uint8_t *frame = mesh_phy_fake_sent(i, &len);
        uint8_t scratch[239];
        mesh_msg_t msg;
        if (!mesh_msg_parse(frame, len, cfg->channels, MESH_CHANNEL_SLOTS, scratch, sizeof scratch, &msg) ||
            msg.data.portnum != 37) {
            continue;
        }
        count++;
        if (inspect) {
            step("beacon: zero-hop broadcast without ACK or response request",
                msg.header.to == UINT32_MAX && !msg.header.hop_limit && !msg.header.hop_start &&
                    !msg.header.want_ack && !msg.data.want_response);
            uint8_t ours[32];
            mesh_pkc_public(cfg->pkc_private, ours);
            step("beacon: modern zero-hop envelope is present and signed",
                msg.data.has_bitfield && msg.data.bitfield == 0 && mesh_verify(ours, &msg.header, &msg.data));
            /* mesh_beacon.proto: message='Hi', offered Walk/AQ==, EU_868,
             * explicitly present LONG_FAST=0 and frequency slot 1. */
            static const uint8_t expected[] = {0x0a, 2, 'H', 'i', 0x12, 9, 0x12, 1, 1, 0x1a, 4, 'W', 'a', 'l',
                'k', 0x18, 3, 0x20, 0, 0x28, 1};
            step("beacon: complete wire offer matches independent protobuf bytes",
                msg.data.payload_len == sizeof expected &&
                    !memcmp(msg.data.payload, expected, sizeof expected));
            step("beacon: Strict uses the shared signing path", msg.data.signature_len == 64);
        }
    }
    return count;
}

static void mesh_test_beacon(void)
{
    os_app_home();
    os_radio_set(OS_RADIO_MESH, false);
    settle(600);
    mesh_config_t cfg;
    mesh_test_config_defaults(&cfg, 0x6b259ffd);
    cfg.signature_policy = MESH_SIGNATURE_STRICT;
    cfg.channels[1] = cfg.channels[0];
    strcpy(cfg.channels[1].name, "Walk");
    strcpy(cfg.beacon_message, "Hi");
    mesh_config_reprepare(&cfg);
    mesh_config_save(&cfg);
    mesh_phy_fake_cad(MESH_CAD_STARTED);
    os_radio_set(OS_RADIO_MESH, true);
    svc_mesh_start();
    svc_mesh_reconfigure();
    for (int i = 0; i < 400 && !svc_mesh_running(); i++) {
        settle(5);
    }
    settle(800);
    int start = mesh_phy_fake_sent_count();
    svc_mesh_test_beacon_due(true);
    settle(400);
    step("beacon: default opt-out never emits", !beacon_outgoing(&cfg, start, false));
    step("beacon: no channel has no implicit authorization",
        svc_mesh_beacon_send() == SVC_MESH_TX_NOT_ALLOWED);
    cfg.beacon_channel = 1;
    mesh_config_save(&cfg);
    svc_mesh_beacon_configure(&cfg);
    step("beacon: selecting a channel alone cannot share its key",
        svc_mesh_beacon_send() == SVC_MESH_TX_NOT_ALLOWED);
    step("beacon: explicit disclosure can be authorized", mesh_beacon_authorize(&cfg));
    mesh_config_save(&cfg);
    svc_mesh_beacon_configure(&cfg);
    mesh_msgs_clear();
    step("beacon: one-shot queues while periodic is off", svc_mesh_beacon_send() == SVC_MESH_TX_OK);
    svc_mesh_beacon_tx_t status = {0};
    for (int i = 0; i < 600; i++) {
        svc_mesh_beacon_snapshot(&status);
        if (status.state == SVC_MESH_BEACON_SENT) {
            break;
        }
        settle(5);
    }
    step("beacon: completion is the actual RF result",
        status.state == SVC_MESH_BEACON_SENT && !status.enabled && status.cooldown_s > 3500);
    step("beacon: exactly one invitation transmitted", beacon_outgoing(&cfg, start, true) == 1);
    step("beacon: invitations do not create or ACK chat history", mesh_msgs_count() == 0);
    step("beacon: repeat taps respect the hourly floor", svc_mesh_beacon_send() == SVC_MESH_TX_COOLDOWN);
    cfg.beacon_enabled = true;
    mesh_config_save(&cfg);
    svc_mesh_beacon_configure(&cfg);
    start = mesh_phy_fake_sent_count();
    settle(300);
    step("beacon: enabling a schedule does not emit immediately", !beacon_outgoing(&cfg, start, false));
    svc_mesh_test_beacon_due(true);
    for (int i = 0; i < 600 && !beacon_outgoing(&cfg, start, false); i++) {
        settle(5);
    }
    step("beacon: due periodic invitation transmits", beacon_outgoing(&cfg, start, true) == 1);
    for (int i = 0; i < 400; i++) {
        svc_mesh_beacon_snapshot(&status);
        if (!status.queued) {
            break;
        }
        settle(5);
    }
    mesh_phy_fake_cad(MESH_CAD_BUSY);
    svc_mesh_test_beacon_due(true);
    settle(700);
    start = mesh_phy_fake_sent_count();
    cfg.beacon_enabled = false;
    mesh_config_save(&cfg);
    svc_mesh_beacon_configure(&cfg);
    mesh_phy_fake_cad(MESH_CAD_STARTED);
    settle(900);
    step("beacon: disabling withdraws prepared periodic packets", !beacon_outgoing(&cfg, start, false));
    cfg.channels[1].psk[0] = 2;
    mesh_config_reprepare(&cfg);
    mesh_config_save(&cfg);
    svc_mesh_beacon_configure(&cfg);
    step("beacon: changed offered key requires new consent",
        svc_mesh_beacon_send() == SVC_MESH_TX_NOT_ALLOWED);
    mesh_beacon_authorize(&cfg);
    mesh_config_save(&cfg);
    svc_mesh_beacon_configure(&cfg);
    svc_mesh_reconfigure();
    settle(1000);
    svc_mesh_test_beacon_due(true);
    mesh_phy_fake_cad(MESH_CAD_BUSY);
    step("beacon: authorized replacement can queue", svc_mesh_beacon_send() == SVC_MESH_TX_OK);
    settle(700);
    start = mesh_phy_fake_sent_count();
    cfg.channels[1].psk[0] = 3;
    mesh_config_reprepare(&cfg);
    mesh_config_save(&cfg);
    svc_mesh_beacon_configure(&cfg);
    mesh_phy_fake_cad(MESH_CAD_STARTED);
    settle(900);
    step("beacon: key edits withdraw prepared manual disclosure", !beacon_outgoing(&cfg, start, false));
    step("beacon: standard preset can be authorized before a profile change", mesh_beacon_authorize(&cfg));
    cfg.use_preset = false;
    cfg.bandwidth_hz = 62500;
    cfg.spread_factor = 7;
    cfg.coding_rate = 5;
    cfg.override_freq_hz = 869617981;
    cfg.beacon_enabled = true;
    svc_mesh_beacon_configure(&cfg);
    svc_mesh_test_beacon_due(true);
    svc_mesh_beacon_snapshot(&status);
    start = mesh_phy_fake_sent_count();
    step("beacon: custom profile invalidates saved disclosure authorization",
        !status.authorized && svc_mesh_beacon_send() == SVC_MESH_TX_NOT_ALLOWED);
    settle(500);
    step("beacon: custom profile never broadcasts a substitute invitation",
        !beacon_outgoing(&cfg, start, false));
    os_radio_set(OS_RADIO_MESH, false);
    settle(600);
    step("beacon: radio off refuses manual TX", svc_mesh_beacon_send() == SVC_MESH_TX_NO_RADIO);
}
