# Servers and MQTT

An app can be on the local network: with a web page of its own, talking to Home
Assistant, or finding out who else is there.

## A web page of the app's own

To set the app up from a phone, to take what a sensor sends or to hand out files. The
manifest names `server`.

```c
#include "os_server.h"

static const char *const JSON[] = {"Content-Type: application/json", NULL};

s_server = os_server_open(&(os_server_cfg_t){.size = sizeof(os_server_cfg_t), .port = 8080});

static void tick(lv_timer_t *t)
{
    os_server_call_t *call;
    while ((call = os_server_next(s_server))) {
        char on[8];
        if (!strcmp(os_server_path(call), "/light") && os_server_value(call, "on", on, sizeof on) > 0) {
            set_light(on[0] == '1');
            os_server_reply(call, 200, JSON, "{}", 2);
        } else {
            os_server_reply_from(call, "/sdcard/appdata/garden/www");
        }
    }
}
```

- Answer every request once.
- Show the address on the screen, `http://<address>:<port>`, with the address from `os_net_status()`. `os_lan_announce()` also gives it a name.
- Anybody on the network can call it. Set `user` and `password` for what not everybody may do.
- While it is open, the status bar shows it, and a notification lets the person stop it.
- Up to six connections at a time. The rest wait.

## MQTT

For Home Assistant and most of what talks to sensors. It is a library that is built
into the app: write `mqtt` in `libs.txt`, or add `--lib mqtt` to the build. The
manifest names `lan`, or `internet` for a broker outside.

```c
#include "mqtt.h"

static void got(const mqtt_msg_t *m, void *ctx)
{
    show(m->topic, m->data);
}

s_mqtt = mqtt_open(&(mqtt_cfg_t){.host = "192.168.1.10", .on_message = got});
mqtt_subscribe(s_mqtt, "home/+/temperature", 1);
mqtt_publish(s_mqtt, "home/hello", "hi", 2, 0, false);

static void tick(lv_timer_t *t)   /* every 50 ms */
{
    mqtt_poll(s_mqtt);
}
```

It connects again by itself. When the broker refuses the user (`MQTT_REFUSED`), it
does not insist: tell the person.

## Who is on the network

Devices, the services they announce, the way to an address and open ports:

```c
#include "os_lan.h"

os_lan_start(OS_LAN_DEVICES, NULL);

static void tick(lv_timer_t *t)
{
    os_lan_info_t i = {.size = sizeof i};
    os_lan_info(OS_LAN_DEVICES, &i);
    for (int k = 0; k < i.count; k++) {
        os_lan_device_t d = {.size = sizeof d};
        if (os_lan_device(k, &d)) {
            show(d.ip, d.name[0] ? d.name : d.vendor);
        }
    }
}
```

Start it when the person asks. On a network that is not theirs, a scan may be taken
for an attack.

## API

[os_server.h](../../components/os_appload/include/os_server.h)

[os_lan.h](../../components/os_appload/include/os_lan.h)

[mqtt.h](../../sdk/lib/mqtt/mqtt.h)
