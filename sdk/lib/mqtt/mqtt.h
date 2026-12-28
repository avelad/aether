/*
 * MQTT 3.1.1 for card apps: a client over os_conn.h, compiled into the app
 * (build-app.py --lib mqtt). QoS 0, 1 and 2, a will, TLS, and a connection that
 * comes back by itself with its subscriptions.
 *
 *     static void got(const mqtt_msg_t *m, void *ctx) { ... m->topic, m->data ... }
 *
 *     mqtt_t *m = mqtt_open(&(mqtt_cfg_t){.host = "192.168.1.10", .on_message = got});
 *     mqtt_subscribe(m, "home/+/temperature", 1);
 *     mqtt_publish(m, "home/hello", "hi", 2, 0, false);
 *     ... from an lv_timer, every 50 ms or so: mqtt_poll(m);
 *
 * Nothing here waits and there is no task: mqtt_poll() does it all, and calls
 * `on_message` from inside. Use a client from one task only. While the app does
 * not poll, nothing is kept alive, and the broker drops it after one and a half
 * times `keep_alive_s`.
 *
 * The manifest names "lan" for a broker on the local network, "internet" for
 * any other.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "os_conn.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct mqtt mqtt_t;

typedef struct {
    const char *topic;
    const char *data; /* a NUL follows it, which `len` does not count */
    size_t len;
    uint8_t qos;
    bool retained; /* the broker kept it from before the subscription */
    bool again;    /* it may have come already (QoS 1) */
} mqtt_msg_t;

typedef enum {
    MQTT_CONNECTING = 0,
    MQTT_ONLINE,
    MQTT_WAITING, /* it did not work: it tries again by itself, at most a minute later */
    MQTT_REFUSED, /* the broker does not want this user or this client: it does not insist */
    MQTT_DENIED,  /* the manifest does not cover the broker's address */
} mqtt_state_t;

typedef struct {
    const char *host;
    uint16_t port; /* 0 = 1883, or 8883 with `secure` */
    bool secure;
    const os_tls_cfg_t *tls; /* as os_conn.h has it */
    const char *client_id;   /* NULL = one of its own, another each time */
    const char *user, *password;
    bool persistent; /* the broker keeps the subscriptions, and what comes with
                      * QoS 1 and 2, while it is away; needs `client_id` */
    uint16_t keep_alive_s; /* 0 = 60 */
    size_t max;            /* the longest message to receive; 0 = 64 KB. Longer
                            * ones are skipped and counted */
    /* What the broker publishes if this client is lost without mqtt_close(). */
    const char *will_topic; /* NULL = none */
    const char *will_data;
    uint8_t will_qos;
    bool will_retain;
    /* `m` and what it points to are only there during the call. */
    void (*on_message)(const mqtt_msg_t *m, void *ctx);
    void *ctx;
} mqtt_cfg_t;

/* Copies `cfg` and starts connecting. NULL when it is not valid or there is no
 * memory. */
mqtt_t *mqtt_open(const mqtt_cfg_t *cfg);

/* Everything happens here. */
void mqtt_poll(mqtt_t *m);

typedef struct {
    mqtt_state_t state;
    os_conn_state_t conn; /* why the last connection ended: OS_CONN_E_CERT... */
    uint8_t refusal;      /* the broker's return code with MQTT_REFUSED: 4 and 5
                           * are the user or the password */
    uint32_t retry_ms;    /* MQTT_WAITING: until the next try */
    int pending;          /* published with QoS 1 or 2 and not confirmed yet */
    size_t unsent;        /* bytes */
    uint32_t received, skipped;
} mqtt_info_t;
mqtt_state_t mqtt_info(const mqtt_t *m, mqtt_info_t *out); /* `out` may be NULL */

/* QoS 1 and 2 are kept until the broker confirms them, across connections, and
 * can be published before there is one; QoS 0 needs MQTT_ONLINE. False when it
 * is not, when the topic is not valid, or when 256 KB or 64 messages wait. */
bool mqtt_publish(mqtt_t *m, const char *topic, const void *data, size_t len, uint8_t qos, bool retain);

/* `filter` may have "+" for one level and "#" for the rest. Kept, and asked again
 * on each connection. A second call for the same one changes its QoS. */
bool mqtt_subscribe(mqtt_t *m, const char *filter, uint8_t qos);
bool mqtt_unsubscribe(mqtt_t *m, const char *filter);
/* 1: the broker has agreed; 0: not yet; -1: it refused, or nobody asked. */
int mqtt_subscribed(const mqtt_t *m, const char *filter);

/* Whether `filter` covers `topic`: to share out what comes. */
bool mqtt_matches(const char *filter, const char *topic);

/* Says goodbye, so there is no will, and frees it. What waits for the broker's
 * confirmation is forgotten. NULL is fine, and so is a call from on_message. */
void mqtt_close(mqtt_t *m);

#ifdef __cplusplus
}
#endif
