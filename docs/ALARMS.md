# Alarms

Up to 24 alarms, each with a time, a weekday mask, a label and a switch. Status:
**built, not yet checked on hardware.**

This was the largest of the proposed apps and, as
[PROPOSED-APPS.md](PROPOSED-APPS.md) predicted, most of the work was underneath
it: an internal filesystem, a headless service, and a hardware alarm the HAL had
never exposed. The app on top is the small part.

## The promise, stated exactly

> **An alarm rings while the device is powered on. The screen may be off or
> locked; the device may not be.**

That sentence is on screen in the app, in all six languages, permanently — not
as a first-run tip. It is the one thing about this feature that will surprise
someone, and discovering it at 06:45 is not acceptable.

There is no sleep support anywhere in this firmware (`esp_sleep` appears
nowhere), so there is nothing to wake *from*. The PCF8563's alarm is armed
alongside every scheduled alarm, and the interrupt is genuinely wired —

```
PCF8563 INT -> XL9535 expander IO12 -> expander INT -> P4 GPIO 5
```

— so the path to a future power-off alarm exists and GPIO 5 can serve as a wake
source. But sleep support, a wake-reason boot path and an RTC-alarm HAL that
survives reset are their own project. Today the chip is a **backstop**: a
battery-backed second opinion that survives the system clock being yanked by
SNTP or a GNSS fix.

## The four pieces

| Piece | What it owns | Where |
|---|---|---|
| `alarm_sched` | when the next alarm is due — pure C, host-tested | [components/alarm_sched](../components/alarm_sched) |
| `os_store` | the internal LittleFS partition, atomic writes | [components/os_store](../components/os_store) |
| `svc_alarms` | the schedule, the store, the ringing | [components/svc_alarms](../components/svc_alarms) |
| `app_alarms` | the list, the editor, the takeover screen | [components/app_alarms](../components/app_alarms) |

### Why the scheduler is its own component

Because these are the failures that ship, and they are arithmetic, so they can
be proven without a board:

- a Monday-only alarm asked about one minute **after** it rang is due next
  Monday, not in one minute;
- an alarm asked about at exactly its own instant is due **next** time, never in
  zero seconds. The service recomputes the moment it fires, so a zero would ring
  it forever. A test walks a Mon/Wed/Fri alarm through a whole week that way and
  asserts three rings, each at 07:00, never twice on a day.

Sunday is bit 0 so the mask matches `struct tm`'s `tm_wday` with no translation
table in between.

### Why the store is not NVS and not the microSD

Not the card: **an alarm that vanishes when you pull the card is not an alarm.**
Not NVS: 128 KB shared with every OS setting is the wrong shape for a growing
record store.

The `storage` partition had sat unmounted since the beginning, and this is what
finally mounted it — as **LittleFS**, not the SPIFFS the partition line named.
SPIFFS corrupts on a power cut mid-write; this is a battery device with no
graceful shutdown, and the thing being stored has to still be there tomorrow
morning. Writes go through `os_store_write()`, which writes to `.tmp` and
renames — atomic on LittleFS, so a power cut leaves yesterday's alarms rather
than none.

### Why the ringing screen is registered at boot

`app_alarms_register()` installs the ring callback, and it runs at startup even
though the app is closed. When an alarm goes off the app is almost certainly not
running, and something still has to take the screen.

The overlay is built on `lv_layer_top()` and moved to the front, because **the
lock screen lives on the same layer** and would otherwise be drawn over it.
Verified rather than assumed: with the device locked, the alarm overlay comes
out as the frontmost full-screen object, above the lock. Snooze and dismiss tear
it down and leave whatever was underneath — the lock screen, the launcher —
exactly as it was.

Closing the app does **not** silence a ringing alarm. The takeover belongs to
the service.

## Sound

The same synthesised 1 kHz tone the Timer uses: 150 ms beeps, 110 ms gaps,
bursts 1.6 s apart. Nothing is loaded, so it works with no microSD.

**It rings through Silent.** `os_audio_alarm_start()` is the one deliberate hole
in the ringer policy — someone who sets 06:45 and then flicks to Silent for a
meeting has not asked to sleep in. Every other alert still obeys the switch.

## First day of the week

The editor's seven day circles start on whatever
`Settings > Date and time > First day of week` says. That is a **region** rule,
not a language one: en-GB starts Monday and en-US Sunday, pt-PT Monday and pt-BR
Sunday. Automatic follows the language, which for every language we ship means
Monday.

The mask numbers days Sunday-first; the UI numbers them week-start-first. Those
two conventions meet in `slot_to_mask_bit()` and nowhere else.

## What still needs a board

- **The RTC alarm has never matched on real hardware.** The simulator emulates
  it by comparing against the clock and latching, which exercises the code but
  not the chip. The register writes go through the vendored driver's
  `RunScheduledAlarm`, verified only by compiling.
- **The tone through the ES8311** at 06:45 in a quiet room — is it loud enough
  to wake someone? A synthesised beep is not a designed alarm sound.
- **Whether one minute of ringing is right** before the service gives up. It
  currently rings until dismissed.
