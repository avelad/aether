# Signal

Four bars over the reading with its unit. A person sees how good it is, and one
who knows the figure has it too.

![Excellent, good, fair, weak and nothing heard](img/signal.png)

Name the kind of radio and give the value: what is good for LoRa is not good for
Wi-Fi.

| Kind | 2 bars from | 3 from | 4 from |
| --- | --- | --- | --- |
| `OS_SIGNAL_WIFI` | −75 dBm | −67 | −55 |
| `OS_SIGNAL_BLE` | −85 dBm | −75 | −60 |
| `OS_SIGNAL_LORA` | −105 dBm | −90 | −75 |
| `OS_SIGNAL_FSK` | −95 dBm | −85 | −70 |
| `OS_SIGNAL_OOK` | −80 dBm | −70 | −60 |
| `OS_SIGNAL_GNSS` | 25 dB-Hz | 35 | 40 |

## Guidelines

- Three and four bars are green, two amber, one grey. Weak is not an error, so it is never red.
- Nothing heard is `os_signal_set_none()`, never a zero.
- A receiver with a scale of its own gives the level itself with `os_signal_set_level()`.
- In a list, it goes in the row's `os_item_side()`.

## API

[os_signal.h](../../components/os_signal/include/os_signal.h)
