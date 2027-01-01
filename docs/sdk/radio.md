# Radio

`os_rf.h` receives with the radios of the board: the LoRa chip, the CC1101 of the
keyboard and the co-processor. It only receives.

| Mode | What the app gets | The manifest names |
| --- | --- | --- |
| `OS_RF_PACKET` | FSK packets, as bytes | `radio` |
| `OS_RF_FRAME` | Wireless M-Bus meters, decoded | `wmbus` |
| `OS_RF_PULSES` | Remotes and sensors, as pulses in microseconds | `pulses` |
| `OS_RF_LORA` | LoRa packets | `lora` |
| `OS_RF_IQ` | The raw signal | `iq`, or `iq24` at 2.4 GHz |

## Listening

Look for a radio that can do it, open it, and say who has it:

```c
#include "os_rf.h"
#include "os_svc.h"

static bool listen_lora(void)
{
    for (int i = 0; i < os_rf_count(); i++) {
        os_rf_info_t info = {.size = sizeof info};
        os_rf_info(i, &info);
        if (!(info.modes & OS_RF_LORA)) {
            continue;
        }
        const os_rf_cfg_t cfg = {.size = sizeof cfg, .mode = OS_RF_LORA, .freq_hz = 433775000,
            .lora_sfs = 1 << 12, .sync = {0x12}, .sync_bits = 8};
        if (os_rf_open(i, &cfg, &s_rf) == OS_RF_OK) {
            os_chip_claim(info.os_chip, "garden", false);   /* its icon in the status bar */
            return true;
        }
    }
    return false;
}
```

And read what comes, from a timer or from a task:

```c
static void tick(lv_timer_t *t)
{
    uint8_t buf[256];
    os_rf_rec_t rec = {.size = sizeof rec};
    while (os_rf_read(s_rf, &rec, buf, sizeof buf, 0)) {
        if (rec.type == OS_RF_REC_LORA) {
            add(buf, rec.bytes, rec.rssi_x2 / 2);
        }
    }
}
```

## Good to know

- Opening the LoRa chip pauses Meshtastic until the app closes. The system tells the person.
- `os_rf_open()` says what is wrong with the settings: `OS_RF_E_FREQ`, `OS_RF_E_BW`… `os_rf_info()` has the limits of each radio.
- A radio that something else is using answers `OS_RF_E_BUSY`.
- If the keyboard is pulled out, a last record comes: `OS_RF_REC_STOPPED`.
- `OS_RF_IQ` with the co-processor needs the Wi-Fi off. Show `os_wifi_busy_page()`, whose button does it.
- Show the strength with [`os_signal`](../components/signal.md).

What each radio can hear, and how well, is in the
[radio reference](../RADIO.md).

## Broadcast FM

`os_fm.h` tunes a station, plays it and reads its name. The manifest names `fm`.

```c
#include "os_fm.h"

os_fm_play(97700000);

os_fm_status_t st = {.size = sizeof st};
os_fm_status(&st);   /* st.name, st.signal */
```

## API

[os_rf.h](../../components/os_rf/include/os_rf.h)

[os_fm.h](../../components/os_fm/include/os_fm.h)

[os_svc.h](../../components/os_svc/include/os_svc.h): `os_chip_claim`, `os_chip_release`, `os_chip_set_tx`
