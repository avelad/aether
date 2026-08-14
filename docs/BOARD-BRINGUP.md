# Bring-up: what to do the day the board arrives

Written against the LILYGO driver at `7d01866` / `cpp_bus_driver 24d8e10`, with
the API surface read rather than remembered. Every item below names what to
measure and what would count as a failure, because a bring-up list whose items
cannot fail is a wish list.

Ordered by *what is unverifiable without hardware and blocks everything else*
first.

---

## 1. The two questions nothing in this repo can answer

**The antenna switch.** `os_svc.h` has carried this since it was written:
ARCHITECTURE §2 leaves open whether the base board's SKY13453 forces LoRa and
the co-processor to share a path in a way that breaks concurrent receive. Our
whole radio model says Meshtastic excludes nothing. **If that is wrong, the
model needs a third arm and several screens change.**

*Measure:* run Remote ID and Meshtastic together, with a known LoRa sender.
Count packets received on each with the other idle, then with the other active.
*Fails if* either count drops materially.

**Does `board_screen_off(true)` cut the backlight, or only the panel?** We call
`hi8561->SetScreenOff()`, which blanks the display. The backlight is a separate
PWM object and nothing stops it. If the LED string stays lit behind a black
panel, the screen-off timeout saves almost nothing, on the single largest draw
the device has.

*Measure:* current draw with the screen on, after the auto-off timeout, and with
`hi8561_backlight->DisableOutput()` called by hand.
*Fails if* the second and third differ.

> **Half of this one is already answered, and it was a bug.** Both panels answer
> `SetBrightness()` by writing DCS `WRDISBV` — right for an AMOLED, which emits
> its own light, and meaningless on a TFT whose light comes from an LED string
> the panel does not drive. **The brightness slider was writing to the wrong
> chip**, and the backlight sat wherever the boot fade left it: 100 %.
>
> Found by reading LILYGO's own application, `lilygobox-espidf`, which drives
> this panel through the PWM and not through the panel command. It is fixed
> here, with their quadratic map (perceived brightness goes as roughly the
> square root of luminance, so a linear duty wastes the bottom of the slider)
> and their 10 % floor. **Still needs the board to confirm the slider now moves
> anything.**

---

## 2. Airplane mode, now that it reaches the rails

`os_radio_apply()` runs at boot and `rails_follow()` after every change, so the
co-processor rail should follow the preference. **This has only ever been tested
against a stub that records what it was told.**

*Measure:* airplane mode on, then confirm the C6 is unpowered — not merely
quiet. A scope on the rail, or simply that the link does not come back without
a re-init.
*Fails if* the chip answers.

Note the cost the code already documents: cutting that rail **reboots** the
co-processor, so leaving airplane mode is a cold start and the link has to be
brought up again. If that turns out to take long enough to be felt, the
alternative is the co-processor's own sleep rather than its rail — which is what
LoRa already does here, and for the same reason.

---

## 3. What the driver offers that we do not use

Each of these is a call that exists, on a peripheral we already own, that we
never make. None is speculative; the signatures are in
`t_display_p4_driver.h`.

| | We do | The driver offers | Why it matters |
|---|---|---|---|
| Screen | `SetScreenOff()` | `SetScreenSleep(bool)` | see §1 — off may not be asleep |
| GNSS | always on | `SetL76kSleep(bool)` | airplane mode leaves GNSS running *by design*; nothing sleeps it when the screen is off and no app wants a fix |
| IMU | always on | `SetIcm20948Sleep(bool)` | only Compass and Level read it |
| Audio | I2S enable/disable | `SetEs8311OperatingMode(kSleep/kPlayback/kCapture)` | we stop the I2S channel and leave the ADC, DAC and analogue bias powered after every recording |
| Power off | — | `PrepareDriversForPowerOff()` | `board_prepare_power_off()` exists and **nothing calls it** |
| Boot | `Init(kSync)` | `Init(kAsync)` | serialises every peripheral bring-up; worth timing both |
| Logs | — | runtime log levels (`80e74fc`) | turn the driver's chatter down in a release build without recompiling |

**The audio one is the most likely to be measurable.** A codec left with its
bias on is a constant draw, and the Recorder is exactly the app someone leaves
running.

---

## 4. Two things the update exposed that are worth a second look

**Per-peripheral init status.** The new driver added idempotent deinit and
rollback on a failed init, and every peripheral has an `Is…Ready()`. Our
`board_init()` still treats `Init()` as all-or-nothing and halts the boot. With
the status flags we could boot degraded — no card, no radio — and *say so*,
which is the behaviour `board_info()`'s flags already imply we have.

**Touch gestures.** The rewritten touch API exposes `gesture`, `edge_touch` and
`SetGestureWakeEnabled(bool)`. A double-tap to wake is a real feature on a
device whose only other way in is the power button. It also means the edge-event
case is now visible to us rather than arriving as a phantom touch at (0,0) —
which is exactly what the migration had to guard against, and which nothing in
the simulator can reproduce.

---

## 5. What LILYGO's own application does that we do not

`lilygobox-espidf` runs on this driver, and its recent history is a list of
problems we have not hit yet because we have no board. Read as evidence, not as
a shopping list.

**Power-off charging.** `db6d89c` boots into a minimal charging screen when the
device is plugged in while off — five seconds of display at 30 % brightness,
then dark. This is what the driver's new `InitMinimal()` (`7d01866`) exists for:
it brings up the expander, the power path, the regulator and the gauge, and
nothing else. **We have no story for a device that is plugged in while off**, and
right now that state does nothing at all.

**Restart is not power-off.** `6e39211` — a restart must not run the power-off
sequence, because dropping the rails and coming straight back is a slower, more
fragile reboot than `esp_restart()`. Worth knowing before wiring
`board_prepare_power_off()` to anything.

**Double-tap to wake**, with real numbers: `ea92927` uses a 350 ms maximum tap,
550 ms between taps, and a 100 px radius. Our power button is the only way in;
the new touch API exposes both a gesture field and `SetGestureWakeEnabled()`.

**The charging indicator, twice.** `56d657d` and `0c78da4` both fix the same
class of bug on the AIR's AXP517: the charging status went false the moment the
battery reported full, so a device sitting on a cable at 100 % stopped saying
so. **We had the same defect** — `charging` was `!discharging && !full_charged`,
which is literally correct and not what any screen wants. There is now an
`external` field, and Settings uses it; the time estimate no longer counts down
to empty while plugged in.

**Touch failure, both ways.** `9d74c11` made the AIR *tolerate* a failed touch
init; `a07d5da`, later, made it *block startup* on one. Worth knowing that they
changed their minds, before we choose.

## 6. The order to do them in

1. §1's two measurements. Both can invalidate a design decision, and finding
   that out after building on top of it is the expensive path.
2. Airplane mode against a real rail (§2).
3. `board_prepare_power_off()` on the power button — the smallest item here, and the
   one whose absence risks a corrupt card.
4. The sleep calls in §3, cheapest first, each with a current measurement either
   side. **A power change nobody measured is a power change nobody made.**
5. Then §5's list, in the order it is written: power-off charging is the one
   with a user-visible hole behind it.
