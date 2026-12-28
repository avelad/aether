# Writing an app for Aether

This is the guide for writing an external app: one that lives on the microSD,
opens from Home beside the built-in apps, and is published through the Store.
How the loader, the packages and the signatures work is in
[EXTERNAL-APPS.md](apps/EXTERNAL-APPS.md); this page is what an author needs.

Every published app is in this repository, under `apps/<id>/`. It reaches
devices through a pull request: CI builds it, a maintainer reviews it, and its
release is signed with the project's key, the one every Aether firmware
trusts (§7). A device opens no package signed by any other key, so there is no
side door to install from; while an app is being written, it runs unsigned
from a directory on the card (§4). A fork that publishes its own apps builds a
firmware that trusts its own key (§8).

## 1. What you need

- **The SDK** of the Aether release you target, `aether-sdk-<api>.tar.gz`,
  attached to every release. It holds the headers, the compiler flags, the API
  table and the tools. In a checkout of this repository, a configured V1
  build (`build_t_display_p4`) stands in for it and gives the same bytes.
- **The ESP-IDF RISC-V toolchain** on `PATH` (`riscv32-esp-elf-gcc`, as
  ESP-IDF 5.5.5 installs it). ESP-IDF itself is not needed.
- **Python 3.**
- **The simulator**, to try the app without a board: a checkout of this
  repository and `./sim/run.sh` ([sim/README.md](../sim/README.md)).

## 2. An app's directory

```
apps/<id>/
    manifest.json   what the app is (EXTERNAL-APPS §2)
    version.txt     its version; release-please's from the first release on
    icon.png        white on transparency, up to 96 px
    src/*.c         the code; headers beside it
    i18n/<P>/*.json optional: string tables, one file per language
    libs.txt        optional: the SDK's libraries it uses, one a line ("mqtt")
```

The `id` is the directory's name: lower-case letters, digits, `_` and `-`.
The manifest gives the name in the six languages Aether speaks (`en`
required), a one-line `description` (at most 159 bytes in each: with a longer
one Aether does not list the app), a `color`, a `category` from
`sdk/categories.txt` and what hardware it `requires` (EXTERNAL-APPS §6). Its
`api` is the API the app is built for (§6).

Strings go through tables, as the firmware's do: `i18n/T/en.json`,
`i18n/T/es.json` and so on become `<id>_i18n_T.inc` at build time, which the
source includes (`apps/walkie/src/walkie.c` shows the pattern). Every string
the user sees is in all six languages.

## 3. Writing it

```c
#include "aether/app.h"

static void on_create(lv_obj_t *root) { /* build the UI under root */ }
static void on_destroy(void) { /* stop and release everything */ }

static const aether_app_t APP = {
    .api = AETHER_API,
    .on_create = on_create,
    .on_destroy = on_destroy,
};
AETHER_APP(APP)
```

An app may call only the names in `sdk/api_symbols.csv`: LVGL, the C library
subset an app needs, FreeRTOS tasks, queues and delays, its data files, NVS
under its own id, notifications, the wake lock, the board queries behind
the capabilities, text entry (`os_input.h`), and receiving with the sub-GHz
radios and the co-processor's raw bursts (`os_rf.h`), the board's position
(`os_location.h`), points on Maps (`os_map.h`), the clock (`os_time.h`), a
small text from the internet (`os_http.h`), any HTTP request (`os_request.h`),
WebSockets (`os_ws.h`), sockets, TLS and ping (`os_net.h`, `os_tls.h`) and
broadcast FM (`os_fm.h`).
The build fails on any
other name, and says which.

Two apps in `apps/` show the whole of it: `2048` is the small one — a game
played by swiping, with its rules in their own file and host tests, and its
game kept on the card; `walkie` drives a radio and the audio path.

**What an app keeps goes on the card**, through `os_appdata.h`:

```c
#include "os_appdata.h"

uint8_t buf[26];
int n = os_appdata_read("game", buf, sizeof buf);   /* -1: no game yet */
...
os_appdata_write("game", buf, n);                    /* atomic */
```

Each app has its own directory, `/sdcard/appdata/<id>/`, kept when the app is
updated and offered for deletion when it is uninstalled. A write replaces the
whole file atomically, even on FAT; streams and large files take a path from
`os_appdata_path()` and use `fopen()`. Put a version byte in what you write,
so a later release can read an older file or ignore it
([EXTERNAL-APPS §11](apps/EXTERNAL-APPS.md)). NVS opens only the namespace
named as the app's id.

**Text is typed into an `lv_textarea` bound with `os_input.h`**.
Binding registers the field; a tap or `os_input_focus()` opens the shared
keyboard on it, and the keyboard accessory types into the same field:

```c
#include "os_input.h"

lv_obj_t *name = lv_textarea_create(root);
lv_textarea_set_one_line(name, true);
lv_textarea_set_max_length(name, 24);
os_input_bind(name);                 /* os_input_bind_multiline(), _number() */
os_input_set_autocap(name, true);    /* after the last bind: a label is prose */
lv_obj_add_event_cb(name, saved, LV_EVENT_READY, NULL);   /* OK or Enter */
...
const char *text = lv_textarea_get_text(name);
```

Turn capitalization on for names, labels and messages and leave it off for
passwords, addresses, keys and search queries; a multiline field has it on
and no OK key, so its app calls `os_input_hide()` when the person is done
([APP-PATTERN §Text input and focus](APP-PATTERN.md)). A field needs no
unbinding: deleting it, or closing the app, releases it.

**Where the board is** comes from `os_location.h`. The manifest names
`gps`: in `requires` when the app is nothing without a position, or in `uses`
when it only does more with one and must open with the location off
([EXTERNAL-APPS §6](apps/EXTERNAL-APPS.md)):

```c
#include "os_location.h"

os_location_start();                                  /* in on_create */
...
os_location_t at = {.size = sizeof at};
if (os_location_get(&at)) {                           /* at most once a second */
    show(at.lat, at.lon, at.accuracy_m);
} else if (at.state == OS_LOCATION_OFF) { ... }       /* or SEARCHING, STOPPED */
```

The receiver is a battery draw: call `os_location_stop()` when the screen no
longer needs it. Closing the app releases it.

**Figures and signal look like the system's.** `os_fmt.h` writes a number, a
unit, a frequency, a distance, a size or an age in the person's language, and
`os_signal.h` draws a signal as four bars over its reading
([UI-DESIGN §29](UI-DESIGN.md)):

```c
#include "os_fmt.h"
#include "os_signal.h"

char s[32];
os_fmt_ago(s, sizeof s, 300);                       /* "5 min ago" */
lv_obj_t *sig = os_signal_create(row);
os_signal_set(sig, OS_SIGNAL_LORA, -97);            /* amber, "-97 dBm" */
```

**An app does not set the volume.** `os_audio.h` declares
`os_audio_set_volume()` for the system, but the API does not export it, so an
app that calls it does not build. `os_audio_volume()` reads it.

**Places go on Maps** with `os_map.h`. The app gives up to 512 points
and Maps shows them as a layer with the app's name and colour:

```c
#include "os_map.h"

os_map_put(points, n, sizeof points[0]);   /* the whole layer, written to the card */
os_map_open("N0CALL-7");                   /* on that point; NULL = on all of them */
```

The tapped point's card has a button back to the app, which reads the point's
id with `os_map_opened()` in `on_create`. The app is closed while Maps is open,
so the layer is what the last `os_map_put()` left: give each point the time it
was `heard` and Maps says how old it is. It survives a restart without the app
being opened ([EXTERNAL-APPS §12](apps/EXTERNAL-APPS.md)).

**The clock** is `os_time_now()` (Unix time) with `os_time_stamp()` to write it
in the user's format. Ask `os_time_is_set()` first: a board that has had neither
network nor GPS has no date, and times kept on the card would be wrong.

**A small text from the internet**, such as a CSV that changes every few
hours, comes through `os_http.h`. The manifest names `internet`: in
`requires` when the app is nothing without a connection, or in `uses` when it
opens without one, which is right for an app that keeps its last download. The
Store shows it before the app is installed:

```c
#include "os_http.h"

os_http_get("https://example.org/orbits.csv", 32 * 1024);   /* at most 32 KB */
...
os_http_t r = {.size = sizeof r};                     /* in an lv_timer */
if (os_http_result(&r)) {
    os_appdata_write("orbits", r.text, r.len);        /* and read it from there */
    os_http_stop();                                   /* frees the text */
} else if (r.state != OS_HTTP_BUSY) {
    why_not(r.state, r.status);
}
```

The firmware downloads in a task of its own: the app needs none, the screen
goes on, and closing the app drops the request. Up to 256 KB, one request at a
time, `https://` only. The answer is the whole text or an error, never half of
it, but nothing says it is the text you expected: a captive portal answers 200
with a page of its own, so parse it before it replaces the copy on the card.

**Be a good client of a server that is not yours.** Every board with the app
asks on its own, and a server that finds them too many blocks the address they
come from:

- keep the text on the card with the time it came, and do not ask again until
  the source has something new, not each time the app opens;
- on 403 or 404 (`OS_HTTP_E_STATUS`) stop: asking again gets the same answer;
- on 429, 500 or 503 wait at least 15 minutes, and keep that time on the card
  too, so closing the app does not forget it;
- never put the person's position, name or call sign in a URL unless they
  asked for exactly that, and say so on the app's page.

**Any other HTTP request** is `os_request.h`: every method, headers of the
app's, a body from memory or from a file, `http://` as well as `https://`, and
several at once. It needs no task either:

```c
#include "os_request.h"

static const char *const HEADERS[] = {"Content-Type: application/json", NULL};
os_request_cfg_t c = {.size = sizeof c, .url = "https://example.org/api/light",
    .method = "PUT", .headers = HEADERS, .body = json, .body_len = strlen(json),
    .max = 16 * 1024};                                /* the answer, in memory */
os_request_t *r = os_request_open(&c);
...
os_request_info_t i = {.size = sizeof i};             /* in an lv_timer */
if (os_request_info(r, &i) >= OS_REQUEST_DONE) {
    if (i.state == OS_REQUEST_DONE && i.status == 200) {
        show(os_request_body(r, NULL));
    }
    os_request_close(r);                              /* always */
}
```

- **Any status is an answer.** `OS_REQUEST_DONE` means that the whole of it came;
  a 404 or a 401 is in `status`, with its page. The `OS_REQUEST_E_` states are
  for when there was no whole answer.
- **The body goes where you say**: to memory up to `max` bytes (4 MB at most),
  to `save_path`, which appears whole or not at all and only with a 2xx, or to
  the app piece by piece with `os_request_read()`, for what never ends or does
  not fit.
- **Ask again on the same server and it is quicker**: the connection is kept
  15 s, which saves the handshake.
- **Redirects** are followed, five at most and never from `https://` to
  `http://`. To another server go only the headers that say nothing of the
  person (`Accept`, `Content-Type`, `Range` and the like): not `Authorization`,
  `Cookie`, nor a key in a header of your own.
- **A machine at home** with a certificate of its own takes `tls`, with the same
  `pin` or `ca_pem` as `os_tls.h`. `user` and `password` are HTTP Basic.
- **A value inside a URL** goes through `os_request_escape()`.
- Up to 16 open, requests and WebSockets together, 6 of them connected at a
  time; the rest wait their turn.

The rules for a server that is not yours, above, are for these too.

**A connection that stays open**, for a chat or a sensor that sends when it has
something, is a WebSocket, `os_ws.h`:

```c
#include "os_ws.h"

os_ws_cfg_t c = {.size = sizeof c, .url = "wss://example.org/live"};
os_ws_t *w = os_ws_open(&c);
os_ws_send_text(w, "{\"subscribe\": \"door\"}");      /* goes once connected */
...
os_ws_msg_t m = {.size = sizeof m};                   /* in an lv_timer */
while (os_ws_next(w, &m)) {
    show(m.data, m.len);
}
if (os_ws_info(w, NULL) >= OS_WS_CLOSED) {            /* over */
    os_ws_close(w);
    try_again_later();
}
```

The firmware answers the server's pings and sends its own after 30 s of
silence, so a connection that died is noticed. It does not connect again by
itself: wait longer after each failure, from a second to a few minutes, because
every board with the app comes back at once when a server restarts. Compression
is not offered.

`test/apps/web` uses both.

**A web page of the app's own**, to set it up from a phone, to take what a
sensor posts or to hand out files, is an HTTP server, `os_server.h`. The app
takes each request from a timer and answers it:

```c
#include "os_server.h"

static const char *const JSON[] = {"Content-Type: application/json", NULL};
os_server_cfg_t c = {.size = sizeof c, .port = 8080};
os_server_t *s = os_server_open(&c);
...
os_server_call_t *q;                                  /* in an lv_timer */
while ((q = os_server_next(s))) {
    char v[8];
    if (!strcmp(os_server_path(q), "/light") && os_server_value(q, "on", v, sizeof v) > 0) {
        set_light(v[0] == '1');
        os_server_reply(q, 200, JSON, "{}", 2);
    } else {
        os_server_reply_from(q, "/sdcard/appdata/mine/www");
    }
}
```

- **Every request is answered once**, by a `os_server_reply` function,
  `os_server_begin()` for an answer that goes on, or `os_server_ws()`, which
  makes a WebSocket of it. One the app leaves for `answer_ms` (30 s) gets a 503.
- **Everybody on the network can call it.** Set `user` and `password` for what
  not everybody may do, and remember that `http://` can be read on the way.
  Orders sent by a page of another site are refused unless `any_origin` is set.
- **A long body** goes to a file when there is a `spool_dir`; without one, more
  than `max` bytes are refused with a 413.
- **Six connections** at a time; the next ones wait, and are not refused.
- **Say where it is.** Show `http://<address>:<port>`, with the address from
  `os_net_status()`. `os_lan_announce("My app", "_http._tcp", 8080)` also makes
  others list it and gives it a name, `aether-XXXX.local`. Keep the address on the
  screen all the same: not every phone resolves such names, and a program that
  asks for the IPv6 address too waits 5 s for it.

**Who is on the network** is `os_lan.h`: the devices with their name and maker,
the services they announce, the hops to an address, and which ports of a machine
answer. Each is started, and read from a timer while it goes on:

```c
#include "os_lan.h"

os_lan_start(OS_LAN_DEVICES, NULL);
...
os_lan_info_t i = {.size = sizeof i};                 /* in an lv_timer */
os_lan_info(OS_LAN_DEVICES, &i);
for (int k = 0; k < i.count; k++) {
    os_lan_device_t d = {.size = sizeof d};
    if (os_lan_device(k, &d)) {
        show(d.ip, d.name[0] ? d.name : d.vendor);
    }
}
```

Start one when the person asks, not when the app opens: on a network that is
not theirs a scan is often reported as an attack.

**MQTT**, for Home Assistant and most of what talks to sensors, is a library
that is compiled into the app: `mqtt` in its `libs.txt`, or `--lib mqtt` (§4).

```c
#include "mqtt.h"

static void got(const mqtt_msg_t *m, void *ctx) { show(m->topic, m->data); }

mqtt_t *m = mqtt_open(&(mqtt_cfg_t){.host = "192.168.1.10", .on_message = got});
mqtt_subscribe(m, "home/+/temperature", 1);
mqtt_publish(m, "home/hello", "hi", 2, 0, false);     /* QoS 0: only when online */
...
mqtt_poll(m);                                         /* in an lv_timer, each 50 ms */
```

It connects again by itself, waiting longer each time up to a minute, and asks for
its subscriptions again. QoS 1 and 2 messages are kept until the broker confirms
them, so they may be published before it is there. It speaks 3.1.1, with a will,
TLS and a session that the broker keeps. A broker that refuses the user
(`MQTT_REFUSED`) is not asked again: tell the person.

**Any other protocol without a task** is `os_conn.h`: one TCP connection, in
the clear or over TLS, that the firmware opens and moves while the app reads and
writes from a timer. The MQTT library stands on it and is an example of its use.

`test/apps/home` uses the server, the announcement, MQTT and the network tools.

**The network, for everything else**, is the C library's sockets: TCP and UDP,
client and server, multicast, IPv4 and IPv6. Code written for them elsewhere
builds as it is, with two things to know: the header is `<sys/poll.h>`, not
`<poll.h>`, and the calls belong in a task of the app's.

The manifest names what the app does, in `requires` or in `uses`, and the Store
says it in words before the app is installed:

| Name | Lets the app |
|---|---|
| `internet` | reach public addresses |
| `lan` | reach the local network (private, link-local, multicast and broadcast addresses) and bind a UDP port |
| `server` | `listen()`: other machines may connect to the app |

A call the manifest does not cover fails with `EACCES`, and the console says
which name is missing. An update that asks for more than the installed version
is left out of *Update all*: the person accepts it from the app's own page.

```c
#include <errno.h>
#include <netdb.h>
#include <sys/socket.h>
#include <unistd.h>

static void ask(void *arg)                           /* a task of the app's */
{
    struct addrinfo want = {.ai_socktype = SOCK_STREAM}, *to = NULL;
    if (getaddrinfo("192.168.1.20", "9100", &want, &to) == 0) {
        int s = socket(to->ai_family, to->ai_socktype, 0);
        if (s >= 0 && connect(s, to->ai_addr, to->ai_addrlen) == 0) {
            send(s, "hello", 5, 0);
        }
        if (s >= 0) {
            close(s);
        }
        freeaddrinfo(to);
    }
    vTaskDelete(NULL);
}
```

- **On the LVGL task nothing waits.** What would block there fails with
  `EWOULDBLOCK`, `connect()` with `EINPROGRESS`, and `getaddrinfo()` of a name
  fails. An app with one small connection can live with that and an
  `lv_timer`; any other wants a task.
- **When the app closes, its connections close.** Whatever a task was waiting
  for returns at once with `ECONNABORTED`, and every later call does the same.
  Leave the loop on it. Nothing stays connected in the background.
- **While an app listens**, the status bar shows it, and a notification gives
  its address, how many are connected and *Stop accepting*. After that `listen()` fails with
  `EACCES` until the app is opened again.
- **Up to 16 sockets** at a time.

**An encrypted connection** is `os_tls.h`, over one of those sockets: what is
under https, wss, mqtts and imaps. The certificate is checked against the public
authorities; a machine at home that has none of theirs is given its own
authority (`ca_pem`) or its one certificate (`pin`). There is no way to skip the
check, and `os_tls_fingerprint()` reads a server's pin so that the person can
compare it once:

```c
#include "os_tls.h"

os_tls_t *c;
if (os_tls_open("example.org", 443, NULL, &c) == OS_TLS_OK) {
    os_tls_write(c, request, len);
    int got = os_tls_read(c, buf, sizeof buf);       /* 0: the server closed */
    os_tls_close(c);
}
```

Its task needs a stack of `OS_TLS_STACK` bytes (5 KB, about half of it for the
app's own use). Opening one takes about a second, most of it arithmetic, and it
holds some 32 KB of PSRAM while it is open.

**Whether there is a network, and how far somebody is**, is `os_net.h`:
`os_net_status()` gives the kind of connection and, to an app that names `lan`
or `server`, the addresses; `os_net_ping_start()` sends echoes from the
firmware's own task and the app reads the result from a timer.

`test/apps/sockets` uses all of it: a server, a question over TLS and a ping.

It is written the way a built-in app is, so the firmware's rules apply:

- [APP-PATTERN.md](APP-PATTERN.md): the lifecycle, fonts that cover every
  language, text input, gestures that must not reach the shade, what runs on
  the LVGL task;
- [COMPONENTS.md](COMPONENTS.md): which shared component to use for
  containers, texts, tabs, choices, filters, empty lists, signal and figures,
  with examples;
- [UI-DESIGN.md](UI-DESIGN.md): sizes in dp (1 dp = 2 px, so a 48 dp touch
  target is 96 px), colours, both orientations, both panels.

## 4. Building and trying it

```bash
python3 aether-sdk-2.0/build-app.py aether-sdk-2.0 out/app.elf apps/<id>/src/*.c \
    --i18n apps/<id>/i18n --api 2.0
```

`--api` is the manifest's. `--lib mqtt` adds a library of the SDK's (`lib/`);
`build-all-apps.py` takes those from the app's `libs.txt`. **In the simulator**, the same command with
`sim/build` in place of the SDK builds `app.so`, a host library the
simulator loads the same way. A directory is the unsigned form of an app, so
put the three files in the simulator's card:

```
$AETHER_SIM_SD/apps/<id>/manifest.json
$AETHER_SIM_SD/apps/<id>/app.so
$AETHER_SIM_SD/apps/<id>/icon.png
```

and check it as every screen is checked: `--shot`, `--landscape`,
`--panel tft`, `--smoke` and `--audit-fonts` ([sim/README.md](../sim/README.md)).

**On a board**, the same directory with `app.elf` goes in `/sdcard/apps/<id>/`.
Put `app.elf`, `manifest.json` and `icon.png` in one directory, and the file
service copies it over USB in one connection; the board takes it in without a
restart ([FILE-SERVICE.md](FILE-SERVICE.md)):

```bash
python3 tools/filesvc/filesvc.py install out/
```

This path was followed on V1 with an app written outside the repository and
built from the SDK tarball alone.

`python3 tools/apps/build-all-apps.py build_t_display_p4 out --throwaway-key`
builds and packs every app under `apps/` as CI does.

## 5. Limits

- **One app at a time.** Its code is loaded into PSRAM when its tile opens and
  unloaded when it closes; Walkie, a 47.5 KB ELF, loads in about 80 ms.
- **Not isolated.** An app runs with the firmware's privileges. What it forgets
  to release is released after `on_destroy`: heap blocks, tasks, queues,
  LVGL timers and async calls, objects on the top and system layers, files,
  sockets, requests, NVS handles and wake locks, up to the counts in EXTERNAL-APPS §7. A crash
  while it opens pauses it (EXTERNAL-APPS §8).
- **Task stacks are internal RAM.** Keep them as small as measurement allows:
  the internal heap is what the radios and the display share. With a card app
  open its largest free piece is under 14 KB (measured on V1). A stack that
  does not fit goes to the low-power RAM, where the task works but slowly: a TLS
  handshake takes 6 s instead of 0.85. The console names the task when that
  happens.
- **Hardware is a capability.** An app that `requires` something is not on Home
  where that is absent (EXTERNAL-APPS §6). Radios on shared buses follow the
  firmware's locking rules ([AGENTS.md](../AGENTS.md), the landmines); to
  receive packets, LoRa, wM-Bus frames, OOK/FSK level runs or the co-processor's I/Q
  bursts, use `os_rf.h` ([RADIO.md](RADIO.md)), which follows them for the app.

## 6. API versions

The API has a version, `major.minor`, in `sdk/include/aether/app.h`, and
`sdk/api_symbols.csv` says in which version each name came (`since`).

- **A minor adds names.** The table only grows, and a new name's `since` is
  the new version. A firmware of API 2.1 opens every app built for 2.0 and 2.1.
- **A major removes or changes names.** Removing a name, or changing a
  function's signature or a structure an app sees, starts a new major at
  minor 0. A firmware opens only apps of its own major: an app built for 1.x
  is refused by a 2.x firmware, with a screen that says which API it was
  built for and sends to the Store for its new version.
- **An app is built for the oldest API it can use.** Its manifest's `api` is
  that version, and the build passes it to the descriptor's `AETHER_API`. The
  build refuses an `api` newer than the SDK's, of another major, or older
  than a name the app imports, so an app opens on every firmware its manifest
  says it does.
- **A major moves every app with it.** The pull request that starts a new
  major rebuilds and raises the `api` of every app under `apps/` in the same
  change, and each app's release follows. A device that keeps the old firmware
  keeps the apps it has; the Store shows the new releases as needing a newer
  Aether. On the new firmware, an app whose release for that major is not out
  yet reads "No version for this Aether yet".

`tools/ci/check-api-table.mjs` checks the table against the last Aether
release (the newest `aether-v*` tag) on every pull request. The first name
added after a release raises the minor; the ones after it join that version
until it is released, since no device has it yet. It refuses a name added
without a new minor, a name removed without a new major, a `since` that is not
the new version, a kept name whose `since` changes, or a version that goes
down. A changed signature is not visible in the table; review is what catches
it.

## 7. Publishing

An app is published by a pull request to this repository that adds
`apps/<id>/`. Its title is a Conventional Commit scoped to the app
(`feat(<id>): add …`, [AGENTS.md](../AGENTS.md)), and it carries:

- `apps/<id>/`, laid out as in §2, with `version.txt` and the manifest's
  `version` both at the first version (`0.1.0` or `1.0.0`);
- an entry in `release-please-apps-config.json`: `"apps/<id>"` with component
  `app-<id>`, `initial-version` the first version, and the manifest's
  `$.version` as an extra file (Walkie's is the model);
- `docs/apps/<ID>.md`, the app's page: what it does, what it needs, what it
  does not do, and what was checked and on which board
  ([apps/README.md](apps/README.md) lists every app);
- simulator screenshots in the pull request: portrait and landscape, both
  panels.

**CI** builds the firmware and the SDK from the pull request's own commit,
then builds and packs every app with a throwaway key
(`tools/apps/build-all-apps.py`), which refuses an app with no release-please
entry, versions that differ, no `api`, an `api` the SDK cannot build for, an
import outside the API or newer than the `api`, an unknown `category`, or no
`docs/apps/<ID>.md`. Its pull request sees no signing key.

**Review** reads the code with the firmware's own care. `.github/CODEOWNERS`
asks the maintainer for it on any change to `apps/`, `sdk/`, `tools/apps/`,
the trusted keys or the apps workflow. An app is not
isolated, so the reviewer looks at what it does with the radios, the card,
the network and the user's data, not only at whether it builds.

**Release.** Once merged, release-please adds the app to the apps' release pull
request, which holds every app waiting for a release; merging that tags
`app-<id>-v<version>` for each. The signing job then waits
in the `release` environment for a maintainer's approval, signs the package
with the project's key, attaches it to the release, and publishes the site
again, so the Store on GitHub Pages offers it ([RELEASES §4](RELEASES.md)).
Later changes are pull requests too, and every one that touches `apps/<id>/`
with a `feat` or `fix` makes its next release.

## 8. In a fork

**To write or try an app, a fork needs no key and no firmware of its own.** The
unsigned directory of §4 runs on any Aether, as long as the app's `api` is one
that firmware has. An app that needs a function the API lacks does need a
firmware with it: propose it here, so that the app opens on everyone's.

A key of your own is for handing out `.aeapp` packages that do not go through
this repository. Only a firmware that trusts the key opens them, so whoever
installs your packages has to run your build of Aether.

1. **Make the key**, once, outside the repository, and keep a copy offline. It
   prints the public half:

   ```bash
   python3 tools/apps/aeapp.py keygen ~/my-apps.key
   ```

2. **Trust it**: add the public half on a line of its own in
   `components/os_appload/trusted_keys.txt`. Leave the project's key there, or
   the Store's apps stop opening.
3. **Build and flash** that firmware (`npm run build:v1`, or your board's).
4. **Sign and check** the directory of §4, which holds `manifest.json`,
   `app.elf` and `icon.png`. The package is named after the app's id:

   ```bash
   python3 tools/apps/aeapp.py pack out/ <id>.aeapp --key ~/my-apps.key
   ```

   ```bash
   python3 tools/apps/aeapp.py verify <id>.aeapp --trust <public key>
   ```

Never commit the secret. For a workflow of your own, store it as the secret
`AETHER_APP_KEY`: `pack` reads it from that variable when there is no `--key`.

**Updates bring back the project's keys.** A fork's firmware looks for updates
in this repository's releases (`OS_UPDATE_RELEASES` in `os_update.h`), and an
official image does not carry your key, so after installing one your packages
say they are not signed by a trusted publisher. Point it at your own releases,
or install only your builds. The Store's catalogue is a separate setting,
`CONFIG_APP_STORE_CATALOG` ([STORE.md](apps/STORE.md)).

The release and Pages workflows do nothing on a push to a fork
([RELEASES §2.3](RELEASES.md#23-in-a-fork)). An app offered to this repository
needs none of this: §7 is the whole path, and the project signs it.
