# Stopwatch & Timer — functionality analysis

**Status: both apps built.** The two open questions were settled before the build — see §8. Two apps, analysed together because they
share the same three problems: which clock to trust, where the counting lives when the app
is closed, and how the device makes a noise it currently cannot make.

---

## 1. The clock trap — verified, not assumed

A stopwatch must **never** use the wall clock. This is not a style preference here: two
callers in this repo move the system clock at unpredictable moments.

| Caller | When |
|---|---|
| `svc_net.c:34` | every SNTP sync once Ethernet is up |
| `svc_gnss.c:169` | on a GNSS fix, which the GPS toggle can trigger at any time |

A stopwatch reading `time()` would therefore jump — possibly *backwards* — mid-run, and a
timer would fire early or late. Both apps use **`esp_timer_get_time()`**: microseconds since
boot, monotonic, immune to every clock correction above. It is also the only source with the
resolution a stopwatch needs.

The cost is that nothing survives a power cycle, which is honest: the device has **no sleep
support at all** (`esp_sleep` appears nowhere in the tree), so it is either on and counting
or off and blank. The PCF8563 has alarm hardware that could one day wake it; nothing is
wired to that today.

---

## 2. The counting cannot live in the app

"Notify me when it finishes" is only meaningful if the user can leave. Apps are torn down on
close — `on_destroy` runs and the UI is freed — so timer state kept in the app would die the
moment it stopped being watched.

So both apps split in two: a **headless counting module** started at boot, and a UI that
merely renders it and sends commands.

> **A gap worth naming.** `ARCHITECTURE.md` describes os_core as having "an event bus and a
> service supervisor". It has **neither** — grepping os_core for either returns nothing, and
> the existing services are started by hand from `app_main.c` (`svc_net_start()`,
> `svc_tiles_init()`, `svc_gnss_start()`). These modules will follow that same ad-hoc
> pattern, because inventing the supervisor as a side effect of building a stopwatch would
> be the wrong place to do it. The doc should be corrected either way.

The timer's fire moment is an `esp_timer` one-shot, so nothing polls and nothing drifts.

---

## 3. The device cannot currently make an alarm sound 🔴

`os_audio` exposes volume and the three-state ringer, and **nothing else** — no tone, no
beep, no sound effect. The board HAL has only raw PCM (`board_audio_play_start/write/stop`).

So an audible alarm is **new work that does not exist**. **Decided: synthesise the tone in
code** — a short sine or square burst generated into a PCM buffer and repeated through
`board_audio_play_write()`. No assets, no microSD dependency, works on a bare device, and it
gives the OS its first reusable "make a sound" primitive, which every future alert wants.
Rejected: a WAV on the card, which would leave the Timer mute without a microSD. Either way the ringer must be honoured, and the helpers for
that already exist: `os_audio_sound_allowed()` and `os_audio_vibrate_allowed()`.

| Ringer | Alarm behaviour |
|---|---|
| Sound | tone + haptic + notification |
| Vibrate | haptic + notification |
| Silent | notification only |

The alarm should also call `os_power_wake()` so a finished timer is visible rather than
buzzing at a dark screen.

---

## 4. Stopwatch

**Decided: it does not run in the background.** Closing the app stops it. That drops §2's
headless module for this app — only the Timer needs one — at the cost of losing a
measurement if you step out to check the map.

One refinement that decision does *not* forbid: the elapsed value and the lap list are
file-scope statics, so they survive `on_destroy` even though the counting does not. Reopening
therefore shows where it stopped rather than a blank 00:00, with Reset to clear it. Losing
laps to a stray tap on Home would be its own bug.

- Start / stop / resume, reset when stopped.
- **Lap** while running: each lap records its own duration *and* the running total, because
  a lap list showing only one of them answers half the question.
- Fastest and slowest laps tinted once there are at least three — cheap, and it is the only
  reason most people look at the list.
- Laps render through `os_list`, so paging is free and there is **no artificial cap**: a lap
  is 8 bytes, and capping a list that already pages was settled against earlier in this
  project.

**Refresh rate.** Centiseconds change 100 times a second; redrawing a label that often is
pointless when the panel and the eye cannot follow it. The display updates on an `lv_timer`
at ~33 ms and the hundredths digit blurs, which is what a stopwatch looks like anyway. The
*value* stays exact — it is read from `esp_timer_get_time()` at draw time, never accumulated
from ticks, so the display rate cannot introduce drift.

---

## 5. Timer

- Duration set with three `lv_roller` columns (hours / minutes / seconds) plus one-tap
  presets (1, 3, 5, 10, 30 min).
- Start, **pause**, resume, cancel. Pause stores the remaining time; resume re-arms the
  one-shot for exactly that.
- A ring drains as time passes, and the end time ("finishes at 10:07") is shown — the one
  place a *wall* clock is the right answer, since it is a calendar statement, not a measure.
- On expiry: notification through `os_notify_post()`, plus tone/haptic per the ringer table.
- **One timer, not several.** iOS grew to many; one is what "a timer" means, and concurrent
  timers need a list UI, per-timer labels and a notification that says which one fired.

---

## 6. Fonts and icons

**Digits.** The largest font compiled in is `montserrat_48`, which is small for a stopwatch
on a 540 px-wide screen. A digits-only face from DejaVu at ~72 px costs **12 glyphs**
(`0-9`, `:` and `.`) — the same trick as the calculator keypad, and cheap precisely because
it is so narrow.

**Icons.** Two more Material Symbols glyphs through `tools/gen-fonts.sh`: `timer` (U+E425)
for the Stopwatch and `hourglass_empty` (U+E88B) for the Timer. Colours must avoid the
fourteen already assigned — and must not repeat the Files/Maps mistake of matching an
existing hex exactly.

Neither app is SD-gated or GPS-gated: they store nothing and need no radio.

---

## 7. Deliberately out of scope

Alarms at a wall-clock time, world clock, a countdown that survives a power cycle, multiple
concurrent timers, lap export to the card. The first is a different app with a different
storage story; the third needs the RTC alarm work described in §1.

---

## 8. Decisions taken

| Question | Decision | Consequence |
|---|---|---|
| Alarm sound | **Synthesise a tone** | New code in `os_audio`, small and reusable; the OS gains its first sound primitive |
| Stopwatch in the background | **No — it stops on close** | Only the Timer needs the headless module; a measurement dies if you leave the app |

### What was built

| Piece | Note |
|---|---|
| `chrono` | Pure C, host-tested: elapsed formatting, second-ceiling, lap extremes, finish time |
| `os_audio_alert_start/stop` | The OS's first way to make a sound — 1 kHz sine synthesised at 16 kHz, where a 10 ms chunk holds exactly ten cycles and loops without a seam click |
| `svc_timer` | Headless countdown on its own task; an absolute deadline from `esp_timer_get_time()`, so a late wake-up costs no accuracy |
| `app_timer` | Rollers + presets, draining arc, pause/resume, finish screen |
| `app_stopwatch` | Laps with per-lap and cumulative times, fastest/slowest tinted, 33 ms redraw |

Two details worth recording. The finish path takes the **UI lock** around `os_power_wake()`,
because waking the screen runs the lock screen's callback and that touches LVGL from what
would otherwise be the timer's own task; the mutex is recursive, so this is safe even though
`os_power` reaches for it too. And the alert **gives up on a busy codec** rather than
fighting Music or the Recorder for the single I2S channel — the notification still fires.

The tests earned their keep again: one asserted that 13:05 plus a minute reads as 2:06 PM.
It reads as 1:06 PM. The code was right and the expectation was wrong, which is the second
time that has happened in this repo and the reason expectations get generated rather than
recalled.

### Still unverified

Everything visual and audible. Specifically: how the synthesised tone actually sounds through
the ES8311 at real volumes, whether a 33 ms redraw of a large digit label keeps up without
tearing, and whether the alert's beep pattern is noticeable rather than annoying. None of it
has run on hardware — which is now sixteen apps deep.
