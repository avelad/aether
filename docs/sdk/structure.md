# Structure of an app

## Files

```
apps/<id>/
    manifest.json     what the app is
    icon.png          white on transparency, up to 96 × 96 px
    src/*.c           the code, with its headers
    i18n/T/*.json     its texts
    libs.txt          the SDK's libraries it uses, one a line (optional)
    version.txt       its version, once it is published
```

The identifier is the folder's name: lower-case letters, digits, `_` and `-`.

## The manifest

```json
{
  "id": "garden",
  "version": "1.2.0",
  "api": "2.0",
  "name": {"en": "Garden", "es": "Jardín"},
  "description": {"en": "Temperature and humidity of the garden's sensors."},
  "color": "#2dd4bf",
  "category": "radio",
  "requires": ["pulses"],
  "uses": ["internet"]
}
```

| Key | What it is |
| --- | --- |
| `id` | The folder's name |
| `version` | The app's version |
| `api` | The oldest [API](versions.md) that has what the app calls |
| `name`, `description` | In `en`, and in `es`, `fr`, `de`, `it` and `pt`. A name has at most 31 bytes, and a description 159 |
| `color` | The app's accent, and its tile on Home |
| `category` | `games`, `utilities`, `radio`, `nfc`, `infrared` or `media` |
| `requires` | What it cannot work without |
| `uses` | What it does more with, but opens without |

### What an app may ask for

An app that `requires` something the board does not have is not shown on Home. The
Store says all of this before installing.

| Name | What it is |
| --- | --- |
| `internet` | A connection to public addresses |
| `lan` | The local network |
| `server` | Other devices may connect to the app |
| `gps` | The position |
| `radio` | A radio that receives packets |
| `lora` | A LoRa radio |
| `pulses` | Remotes and sensors, pulse by pulse |
| `wmbus` | Wireless M-Bus meters |
| `iq` | The co-processor's raw signal, 1850 to 2700 MHz at 16 MS/s: V1 |
| `iq24` | The same at 2.4 GHz, at 16 or 20 MS/s: every board |
| `lr2021` | The LR2021 radio |
| `fm` | Broadcast FM |
| `walkie` | Voice on PMR446 |
| `fft` | The LR2021's fast spectrum |
| `nrf24` | The 2.4 GHz radio of the keyboard |
| `subghz` | Any sub-GHz radio |
| `keyboard` | The keyboard is attached |
| `mic`, `audio`, `haptic` | The microphone, the speaker, the vibration |

## Its life

```c
#include "aether/app.h"

static void on_create(lv_obj_t *root) { /* build the screen in root */ }
static void on_destroy(void) { /* stop what is running */ }

static const aether_app_t APP = {
    .api = AETHER_API,
    .on_create = on_create,
    .on_destroy = on_destroy,
};
AETHER_APP(APP)
```

| Function | When it is called |
| --- | --- |
| `on_create` | The app opens |
| `on_destroy` | It closes: *Home*, *Back*, or another app. Save here what is pending |
| `on_resume` | A view that was over the app's screen has closed |
| `on_back` | *Back*, on the app's first screen. Return `true` if the app did something with it |
| `on_home` | *Home* |

Only `on_create` is needed. One app runs at a time, and it does not go on in the
background.

What an app forgets to release (timers, tasks, files, memory, connections, radios)
is released when it closes.

## Several screens

A detail is a view over the app's first screen. *Back* closes it.

```c
static const os_view_t DETAIL = {.on_create = detail_create, .on_destroy = detail_destroy};

os_view_push(&DETAIL);
```

`on_create` of the app is not called again when the view closes. Bring the list up
to date in `on_resume`.

To draw a screen again from one of its own events, ask for it: an event of a button
must not delete that button.

```c
static void tab_cb(lv_event_t *e)
{
    s_tab = (int)(intptr_t)lv_event_get_user_data(e);
    os_view_redraw(render);   /* once this event has ended */
}
```

## Work that takes time

The code of an app runs on the task that draws the screen, so nothing there may
wait. There are two ways to do more:

- **A timer**, for what is looked at now and then. Most of the API is made for this: ask for something, and read the result from the timer.

```c
s_timer = lv_timer_create(tick, 500, NULL);   /* twice a second */
```

- **A task**, for what computes or waits. It must not touch the screen: leave the result in a variable or a queue, and let a timer draw it.

```c
xTaskCreate(decode_task, "decode", 4096, NULL, 4, &s_task);   /* the stack is in bytes */
```

Keep stacks small. They live in the internal memory, which the radios and the screen
share.

## Keep the screen on

An app that listens, records or measures while nobody touches it keeps the screen
on:

```c
os_power_wake_lock();     /* in on_create */
os_power_wake_unlock();   /* in on_destroy */
```

An app that only shows what it has lets the screen turn off.

## What an app does not do

- **It does not change the volume.** The person does. `os_audio_volume()` reads it.
- **It does not turn radios on or off by itself.** When the Wi-Fi is in the way, [a notice](../components/notice.md#when-the-wi-fi-has-the-radio) asks the person.
- **It does not write outside its folder** of the card.

An app is not isolated from the system: it has the same powers. That is why every
app in the Store is [reviewed](publish.md). One that crashes while it opens is
paused, and the person decides whether to open it again.
