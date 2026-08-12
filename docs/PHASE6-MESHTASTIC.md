# Phase 6 — Meshtastic over LoRa

The reasoning behind Phase 6. Status lives in [ROADMAP.md](ROADMAP.md) and
nowhere else; this file carries the *why*, the decisions already taken, and the
things that will be forgotten if they are not written down.

**Scope, decided:** LoRa only. **No MQTT** — no internet bridge, no
uplink/downlink toggles, and none of the configuration tree that hangs off
them. That is the half of Meshtastic that makes least sense on a device carried
out of range of everything.

---

## 1. The radio, and the seam that makes it replaceable

The base board has an **SX1262**; the AIR has an **LR1121**. Both on SPI1, and
the public driver (v2.1.0) drives them through **RadioLib**, which is an Arduino
library — its header is `radiolib_cpp_bus_driver_library.h` and the entry point
is `InitSx1262()` over a `RadioLibHal`.

> **Superseded, and in the best possible direction.** That paragraph was written
> when the driver was pinned to v2.1.0. Since the pin moved to `main` commit
> `2a039bd` and `usp_cpp_bus_driver` was vendored (see
> [ROADMAP](ROADMAP.md#phase-0)), **RadioLib and Arduino are gone from this
> project entirely** — verified, not assumed: zero references to either in the
> pinned driver's sources, and `managed_components/` no longer contains
> `llgok__arduino_cpp_bus_driver`, `llgok__radiolib_cpp_bus_driver` or
> `jgromes__radiolib`. They were transitive dependencies of v2.1.0 and the pin
> dropped them.
>
> What the driver offers instead is `InitSx1262()` / `InitLr1121()` over
> **Semtech's own SX126x driver** (`usp_cpp_bus_driver/third_party/usp`, the
> Lora-net reference code): `sx126x_set_lora_mod_params`,
> `sx126x_set_rf_freq`, `sx126x_set_lora_pkt_params`, `sx126x_cfg_rx_boosted`,
> `sx126x_get_lora_time_on_air_in_ms` — the last of which hands us the
> duty-cycle accounting instead of us estimating it.
>
> **So `mesh_phy_radiolib.cpp` will never be written.** The seam below is still
> worth having — the LR1121 on the AIR is a different chip behind the same
> interface, and the fake PHY is what makes M1 testable — but the "one Arduino
> file" it was designed to quarantine no longer exists. That was the original
> requirement for this phase, and it is met by accident of the driver update.

The driver's `main` had already moved off RadioLib (commits `c7f7140`,
`b4bd873`, `e702c56`) onto `usp_cpp_bus_driver`, which at the time
could not be fetched by anyone outside LILYGO.

**Decision: one seam, native implementations.** Everything above the radio talks
to one interface:

```c
typedef struct {
    bool (*configure)(const mesh_radio_cfg_t *cfg);   /* freq, bw, sf, cr, power */
    bool (*send)(const uint8_t *buf, size_t len);
    void (*set_rx_handler)(void (*fn)(const uint8_t *, size_t, int rssi, float snr));
    uint32_t (*airtime_ms)(void);                     /* for the duty-cycle budget */
} mesh_phy_t;
```

Two implementations, never both linked:

| | When | Notes |
|---|---|---|
| ~~`mesh_phy_radiolib.cpp`~~ | never | **Dropped.** RadioLib is no longer in the project — see the note above |
| `mesh_phy_sx1262.c` | M2 | over the driver's `InitSx1262()` and Semtech's `sx126x_*` calls. No Arduino |
| `mesh_phy_lr1121.c` | later | the AIR's chip, same interface |
| `mesh_phy_fake.c` | tests | reads and writes packets from files; the whole stack is host-testable with it |

RadioLib already arrives through `llgok/arduino_cpp_bus_driver`, which v2.1.0
pulls in regardless — so this adds nothing to the binary that is not there
today. What it buys is that swapping it later is **one file**, and that M1 below
can be finished and tested before any radio exists.

---

## 2. Transmit power — the chip decides, and it says 22

The community SFNarrow config says **27 dBm**. Two separate facts, and the
usual reading of them is wrong:

**The frequency is not the problem.** 869.618 MHz sits inside the
**869.4–869.65 MHz** sub-band, which in the EU permits substantially higher
power (commonly cited as 500 mW ERP, i.e. 27 dBm) at a **10 % duty cycle** —
and that is precisely *why* SFNarrow chose that frequency. An earlier note in
this project said 27 dBm "exceeds the EU868 limit"; that was wrong for this
sub-band and is corrected here.

**The chip is the problem.** The SX1262's PA tops out at **+22 dBm** and the
LR1121's high-power PA likewise. Neither board carries an external amplifier.
So a node configured for 27 dBm transmits at 22 and says nothing about it.

**What we do:** offer the range the fitted chip actually supports, show the
ceiling on the screen, and when a config arrives asking for more — an imported
community preset, a QR — **say it was clamped** rather than display 27 and emit
22. The duty-cycle budget is shown for the same reason: at 10 % it is a real
constraint, not a formality, and the radio screen already has a place for it.

> To verify on hardware before shipping any number: the actual conducted power
> at each setting, and whether the driver's RadioLib path exposes the SX1262's
> high-power PA configuration or leaves it at the default.

---

## 3. Presets — EU868, all of them, plus SFNarrow

The list is **ours**, not Meshtastic's enum, for one reason: **SFNarrow is not a
preset**. It is `use_preset = false` with hand-entered bandwidth, spreading
factor and coding rate *plus* a frequency override. A UI built around the enum
cannot express it, so each entry in our list carries its full parameter set and
SFNarrow is a first-class row like any other.

**SFNarrow, verified from the community document:**

| Field | Value |
|---|---|
| Region | EU 868 |
| Use preset | **off** |
| Bandwidth | 62.5 kHz |
| Spreading factor | SF 7 |
| Coding rate | 4/5 |
| Frequency override | **869.618 MHz** |
| Frequency slot | 4 |
| Hop limit | 5 |
| TX power | 27 dBm *(clamped to the chip — see §2)* |
| Boosted RX gain | on |
| Channel 0 | name `SFNarrow`, PSK `AQ==` |

`AQ==` is the **default key**: it encrypts, it does not protect. Anyone on the
same preset reads the traffic. The channel screen says so.

**All EU868 presets ship, and they live in exactly one file.**
`components/meshtastic/mesh_presets.c` holds a plain table — name, bandwidth,
spreading factor, coding rate, optional frequency override, and whether it is a
stock Meshtastic preset or a community one. One file so a correction is one
diff, and a host test asserts the invariants that a table invites: unique
names, legal BW/SF/CR combinations, and any override inside the region's band.

A card override (`/sdcard/Meshtastic/presets.txt`, same shape) is worth having
so a new community config can be tried in the field without a reflash — the
built-in table stays the fallback, exactly as the vendor tables work.

**The stock presets are now pinned** against `modemPresetToParams()` in
`src/mesh/MeshRadio.h` at **v2.7.26.54e0d8d**, and checking them turned up three
things the earlier plan had wrong.

**ShortTurbo and LongTurbo cannot be offered in Europe.** Both are 500 kHz, and
EU868's whole span is 250 kHz — `RDEF(EU_868, 869.4f, 869.65f, 10, 0, 27, …)`.
The firmware checks exactly this (`if ((freqEnd - freqStart) < bw / 1000)`) and
responds by *silently* refusing the setting and falling back to LongFast.
Offering them would be offering a choice that quietly becomes a different one,
so the table ships **seven** stock presets plus SFNarrow, not nine.

**SFNarrow's frequency is not arbitrary.** `numChannels = floor(span / bw)`
gives EU868 four slots at 62.5 kHz, and `freq = freqStart + bw/2 + (slot-1)*bw`
puts slot 4 on **869.61875 MHz** — the 869.618 the community document quotes.
The slot and the frequency are the same fact, not two settings that have to
agree.

**LONG_MODERATE is called `LongMod`**, not "LongModerate"
(`DisplayFormatters::getModemPresetDisplayName`). That is not cosmetic: see
below.

### The channel name is not the channel name

The single most dangerous thing found so far, and it was already written into
this codebase before it was caught.

`Channels::generateHash()` hashes `getName()`, **not** the stored name field —
and `getName()` substitutes the preset's display name whenever the stored name
is empty. The primary channel stores `""`. So the default channel's hash is
`xorHash("LongFast") ^ xorHash(key)`, **not** `xorHash("") ^ xorHash(key)`,
which is what this document and the first implementation both said.

The consequence of getting it wrong is not a crash. It is a channel byte no real
node ever transmits, so every default-channel message from every other node is
skipped as a hash miss — a radio that looks broken rather than misconfigured,
with nothing in any log to say why. The same substitution feeds the frequency
slot, so the two must come from one function; that is
`mesh_channel_effective_name()`.

Which is also why the preset names have to be the firmware's exact strings.
"LongModerate" would hash to a different channel *and* a different frequency
slot than "LongMod".

*(Superseded plan: the stock table was to be checked against `RadioInterface`
and meshtastic.es before any number was written. It was, and this is the
result.)* They
are widely published and easy to get almost right, which is the dangerous kind
of easy: a wrong coding rate does not fail, it just never decodes. Treat the
table as unverified until it is checked against the firmware's own
`RadioInterface` definitions and against meshtastic.es for the Spanish usage.

---

## 4. What the mesh actually does, and what we implement

The list below exists because the first two passes at this analysis missed
half of it. Meshtastic is not "text over LoRa".

### In v1

| Feature | Why it earns its place |
|---|---|
| Primary + secondary channels (8 slots) | The mesh has them; a client that only does channel 0 cannot join a group |
| **Join / share a channel by QR** | The `meshtastic.org/e/#…` link is base64url protobuf — **we already have the reader (C2) and the generator (C1)**. Best-value integration in the phase. **Codec done** (`mesh_url.c`), in Meshtastic's own two modes; what remains is the two screens |
| Text on a channel | The point |
| **Direct messages** | Addressed to a node number instead of broadcast. Works **without PKC** |
| Acknowledgements and retries | `want_ack`; a message with no ack must say so rather than look sent |
| Node list with **hop count** | `hop_start − hop_limit` from the header, plus the neighbour it arrived through |
| **Node position** | Latitude, longitude, altitude, and distance/bearing against our own GNSS |
| **Nodes on the map, with a layers button** | The map already draws Remote ID aircraft on `s_air` with the same projection; mesh nodes are a second layer. The button says what is DRAWN, never what the radio listens to |
| Our own position broadcast, with precision | See §6 — a privacy decision with a Settings screen, off by default |
| **Rebroadcast mode** | Whether we relay other people's traffic. On a battery handheld this is the single biggest power and airtime decision |
| Device role — **CLIENT or CLIENT_MUTE** | See §5.1. Default CLIENT, because that is Meshtastic's own default and deviating quietly would surprise |
| **Telemetry** | Other nodes' battery and voltage, and **channel utilisation** — the number that tells you the mesh is congested rather than broken. Ours goes out on an interval that is configurable and can be off, because it is airtime like anything else |
| Duty-cycle and airtime budget | A 10 % limit is a real constraint; the radio screen shows what is spent |
| Message notification | Fires with the app closed, through `os_notify`. **Per channel and for direct messages separately** — see §4.1 |

### 4.1 Notifications, favourites, and two things the OS does not do yet

Settled while drawing M4, and two of them are OS work rather than app work.

**Notifications are configurable per conversation.** One switch for direct
messages and one per channel, in *Settings › Meshtastic › Avisos* **and** on a
long-press of the conversation row — the same setting in both places, because
nobody walks to Settings to silence a channel that is bothering them right now.
Silencing is not leaving: a muted channel still receives and still counts
unread, and the difference shows the moment it is opened.

**Tapping a notification opens the conversation it came from — the seam is
built.** `os_notify_post_ref()` stores an opaque string beside the notification
and `os_notify_take_ref()` hands it back as the app comes forward; nothing in
`os_notify` interprets it. It is consumed on read, so opening the app by hand
afterwards does not land back on the same conversation, and the **shade path
captures it from the tapped card** rather than by looking up the app id —
several notifications from one app can be waiting, and opening the newest when
the oldest was tapped is the wrong conversation. The Calendar wants the same
thing for an event, which is why it lives there and not here.

**Many notifications collapse into one.** A busy mesh cannot give a banner per
packet. The rule is: one unread conversation posts its own line and opens that
thread; two or more become a single "7 unread messages in 3 conversations" that
opens the list. The mechanism already exists — `os_notify_update()` replaces a
notification in place, matched on app id and *title*, without re-sliding the
banner or adding another unread — so the title stays "Meshtastic" and only the
body changes.

**Favourites — built** (`mesh_nodedb.c`). The node list is 107 entries on a real Spanish mesh, and sorting
by last-heard buries exactly the node somebody cares about. A favourite pins to
the top **even when it has not been heard for days**, which is precisely when it
is worth seeing. Two rules fell out of building it, and both have negative
controls: a **full table never evicts a favourite** — one that vanished the
moment the mesh got busy would be the opposite of pinned, and on 107 nodes busy
is normal — and when *every* slot is pinned, a new node is **refused rather than
swapped in**, which is honest and rarer than losing the nodes somebody chose.

The order is computed on insert, not on read: a list that re-sorts while
somebody is scrolling moves the row out from under their thumb, and on a mesh
where a packet lands every few seconds that would be constant.

**And it gets cleaned out.** Eviction only fires when the table is full, which
on a quiet mesh is never — so a device left running for a year would show a
hundred nodes that stopped existing months ago. `mesh_nodedb_prune()` forgets
anything unheard for **a month**, the same cutoff the Calendar's prune uses, and
returns the count so a screen can say "forgot 34 nodes" rather than silently
shrinking.

Two rules, both with negative controls. **A favourite is never pruned** — a
repeater somebody depends on going quiet for a month is exactly when they want
to see that, not to have the evidence deleted. And **a clock that jumped
backwards prunes nobody**: `last_heard_s` is wall clock, so an SNTP step or a
GNSS fix correcting the RTC puts every timestamp in the future, and unsigned
arithmetic would then make every node look ancient and empty the list in one
call. Same class of bug as the position timer, opposite safe direction — there
the answer was "send anyway", here it is "touch nothing".

**No microSD is not our screen to draw.** `.needs_sd` is the established
pattern: the launcher tile dims to 40 %, the app refuses to open, and a tap
shows a five-second explanation. An earlier M4 mockup invented an in-app "insert
a card" screen, which would have been a second answer to a question the OS
already answers. The only hand-written part is the `WHY_*` entry in
`app_launcher.c` — see [APP-PATTERN.md](APP-PATTERN.md).

### In v2, deliberately not v1

- **PKC direct messages** (X25519 + AES-CCM). Without them a DM is *addressed*,
  not *private from the channel* — and the UI must say exactly that rather than
  imply otherwise.
- **Waypoints** — shared map pins. Pairs naturally with the Maps layer and is
  genuinely useful in the field; it is v2 only because it needs the map layer
  from v1 to exist first.
- **Emoji reactions** (the tapback flag on the Data payload). The font work in
  §5.2 is the prerequisite.
- **Traceroute** — asks the mesh for the actual path to a node. The best answer
  to "how does this reach me", and a small module.
- **Canned messages** — fixed quick replies. An on-screen keyboard is slow and
  a glove makes it slower; this is worth more here than on a phone.
- Favourites and ignored nodes.

### Out, and why

- **MQTT**, entirely — decided.
- **Remote administration** (configuring another node over the air). It is a
  whole permission model and a second config surface. The community document's
  section 2 describes it; it is not v1 or v2.
- **Store & forward** — belongs to a mains-powered router, not a handheld.
- **Range test** — floods the channel by design.
- **Neighbour info**, **detection sensor**, **audio/codec2**.
- **Time from the mesh**: we have GNSS and SNTP. Worth reading as a fallback
  only if it turns out both are commonly absent.

---

## 5.1 CLIENT and CLIENT_MUTE, since the names do not say it

Both take part in the mesh fully: both send, both receive, both appear in
everyone's node list. **The only difference is whether we repeat other people's
packets.**

- **CLIENT** relays. A packet that arrives with hops left is retransmitted, so
  our node extends the mesh's reach for everybody else. That costs battery and
  eats our share of the duty cycle, and neither is small: relaying is
  transmitting, and transmitting is the expensive thing a LoRa radio does.
- **CLIENT_MUTE** does not relay. It is a leaf: it talks for itself and stays
  quiet for everyone else. Cheaper, and invisible to the mesh's routing.

The trade is not obvious in either direction, which is why it is a setting and
not a default we hide. A handheld in a pocket with a small internal antenna
often adds little coverage by relaying, and in a dense area it can make things
*worse* by adding collisions to a channel that already has enough. But a mesh
where everyone is muted does not route at all.

**Default CLIENT**, because that is Meshtastic's own default and a client that
silently refuses to relay is a bad citizen nobody asked to be. The screen says
what the choice costs in one line, and CLIENT_MUTE is one tap away for anyone
watching their battery.

`ROUTER` is deliberately not offered: it tells the mesh to prefer you as a relay
and belongs to a mains-powered node with a real antenna, not to something
running off a battery in a rucksack.

## 5.2 Emoji, because the mesh already speaks in them

Spanish Meshtastic traffic is full of emoji and this OS currently renders every
one of them as a box. Worse, that is *silent*: `--audit-fonts` checks the
strings we ship, not the text somebody else sends us.

**Colour, and the first answer here was wrong.** This section originally said
monochrome, on the grounds that LVGL fonts are alpha bitmaps and colour emoji
would need "an image pipeline nobody needs". Both halves of that were worth
checking, and only the first survived.

The font part is true: `lv_font_conv --bpp 4` stores four bits of *alpha* per
pixel and the colour comes from the label at draw time, so a font has nowhere to
put a second colour. But LVGL ships `lv_imgfont`, which maps a codepoint to an
image and hands back an `lv_font_t*` that drops into the same `.fallback` chain.
It is a Kconfig option, not a port.

What settled it was building the monochrome version and looking at it. At 16 px
the boxed-letter glyphs read fine — 🆗 and 🆘 were legible, against expectation —
but 😀 😂 🙂 😉 😅 collapse into five near-identical circles, ❤ comes out as a
hatched outline, and the skin-tone modifiers render as cross-hatched squares.
A picker of five indistinguishable faces is not a picker.

Two facts made the colour path safe, both read out of LVGL rather than assumed:

- `lv_draw_sw_letter.c` passes the label's text colour as `img_dsc.recolor`, but
  `lv_draw_image_dsc_init()` memzeroes the descriptor and nothing sets
  `recolor_opa`, so it stays `LV_OPA_TRANSP` and the image keeps its colours.
  **If a future LVGL starts setting `recolor_opa`, every emoji becomes a
  silhouette.** That is the line to watch on an upgrade.
- `lv_imgfont`'s callback returning NULL lets the fallback walk continue, so a
  codepoint we do not carry still reaches LVGL's placeholder box.

**Noto Color Emoji** (SIL OFL 1.1) is the source, in its **CBDT bitmap** form —
not the COLRv1 build from `google/fonts`, which Pillow's FreeType rasterises to
an empty bitmap. CBDT carries a single 109 px strike and FreeType refuses every
other size, so `tools/gen-emoji.py` renders at 109 and resamples down.

**It slots into machinery that already exists**, which is what makes this small:

- `aether_font_16` had **no fallback** — it carries the LVGL symbols itself. So
  `aether_font_16.fallback = emoji_font_text()` is one line in `os_ui.c` and one
  in `os_ui_sim.c`, and every label in the OS gained emoji at once without a
  single call site changing.
- The keyboard already replaces the maps for `SPECIAL` and `USER_1`, which
  leaves **`USER_2` free** for the picker. No new widget.

**Cost:** 44 glyphs at two sizes is **143 KB** — 1.4 % of the 10 MB app
partition, against a 1.4 MB binary. Two sizes because LVGL images are fixed
bitmaps: 18 px sits on a line of the 21 px UI font, 28 px is the picker, where an
18 px glyph on an 84 px key looks like a mistake.

**A proposed set of ~40**, chosen for what a mesh conversation actually needs
rather than for what is popular on a phone — to be confirmed against real
Spanish traffic before anything is generated:

| Group | |
|---|---|
| Answers | 👍 👎 ✅ ❌ ❓ ❗ 🆗 🙏 |
| Trouble | ⚠️ 🆘 🔥 🚑 |
| Faces | 😀 😂 🙂 😉 😅 😎 🤔 😢 ❤️ 🎉 |
| Where | 📍 🗺️ 🧭 🚶 🚗 🏍️ 🚲 🏔️ 🌲 |
| Weather and time | ☀️ 🌧️ ⛈️ ❄️ 🌙 ⏰ |
| Kit | 🔋 📡 🔦 🎒 ☕ 🍺 |

**Two details that would have bitten, and how they were dealt with.**

*Variation selectors.* Several of these are a base character plus U+FE0F —
❤️ is U+2764 U+FE0F, ⚠️ is U+26A0 U+FE0F. LVGL's `lv_text_is_marker()` skips
U+200B–200F (so the **ZWJ** in 👨‍👩‍👧 is already dropped for us) and U+FEFF, but
**not** U+FE0F, so a heart would draw as a heart followed by a box. Rather than
filter strings on every path, U+FE0F is carried as a **1×1 transparent image**:
it resolves, occupies nothing, and no call site has to know. The skin-tone
modifiers U+1F3FB–1F3FF get the same treatment, so 👍🏽 degrades to 👍 — which is
what Unicode says a modifier means when it cannot be applied, and Android users
send it constantly.

*What we do not have.* A small set means incoming messages will carry emoji we
have never seen, and LVGL's answer is a box. That is the honest signal and it is
kept. A ZWJ sequence we do not carry reads as one box per person rather than as
one box per codepoint, because LVGL drops the joiners itself. If that turns out
to read as corruption in real traffic, collapsing a run of boxes into a single
placeholder is a message-path job, not a font one.

Worth knowing while we are here: Meshtastic carries an **emoji flag** on the
Data payload for reactions — a "tapback". Not v1, but the field exists and the
font work is a prerequisite for ever using it.

## 6. Position privacy is a decision, not a checkbox

Broadcasting our own position puts a person's location on an unencrypted-by-
default channel that anyone within range can hear. Meshtastic offers a precision
control; we surface it as a *choice with a stated consequence*, defaulting to
**off**, and never turn it on as a side effect of anything else.

**It is configurable in Settings**, not hard-wired: a switch to broadcast at
all, the precision to broadcast at (a deliberately coarse option matters — many
people want to be findable to within a kilometre and not to within ten metres),
and the interval. Off by default; everything else is the user's call.

**Built, and the rule is the firmware's** (`truncateCoordinate()` in
`src/mesh/PositionPrecision.cpp`, v2.7.26.54e0d8d):

```
truncated = coord & (UINT32_MAX << (32 - precision));
truncated += (1UL << (31 - precision));
```

The second line is the one that would be left out, and leaving it out is a leak
rather than a rounding detail: masking alone snaps every position to the **low
corner** of its square, so a listener who knows the precision knows you are
north-east of the reported point and never south-west of it. Adding half a
bucket reports the middle, and the error says nothing extra. There is a negative
control for exactly that.

Two things came out of building it:

- **Upstream had this bug and fixed it.** `getPositionPrecisionForChannel()`
  now carries the comment *"No module settings: fail closed. A PRIMARY channel
  used to default to 32 here, leaking an exact position on a sharing-disabled
  channel."* Anything of ours that cannot determine a precision returns 0 — no
  position — never 32. Turning the switch on lands on the **coarsest** offered
  option, never on exact.
- **The screen says metres, not bits.** "13 bits" tells nobody anything; "~6 km"
  tells them what they are agreeing to. The labels are computed from the same
  bucket arithmetic the truncation uses, so they cannot drift from it. A first
  attempt returned metres and floored sub-metre squares to 0 — which already
  meant both "nothing sent" and "exact", one value carrying three meanings; the
  test caught it and the unit is centimetres.

**Where we diverge, deliberately:** Meshtastic stores precision *per channel*.
Ours is one device-wide choice, because it is a statement about the person
carrying the device rather than about a channel, and v1 has one primary channel.
`mesh_position.h` is the seam it would move behind.

The same argument applies to the channel QR: it carries the key, so whoever
photographs it is in. The sharing screen says that on the screen, not in a
manual.

**And the link has two modes, which is a bigger distinction than it looks.**
Read out of Meshtastic-Apple's `MeshtasticChannelURL.swift` and its tests:

- `#<payload>` **replaces** the receiver's channel list *and their radio
  configuration*. It is how somebody hands over a whole setup.
- `#<payload>?add=true` **adds** channels and carries **no LoRa config at all**,
  so joining a friend's group cannot silently move your radio onto their preset.

Only the sender knows which they meant, so the sharing screen has to offer the
choice and the join screen has to say which arrived. The `?add=` may sit inside
the fragment or as an ordinary query — the official parser takes either, so we
take either.

**Where Meshtastic and we differ on position, deliberately.**
`Channels::initDefaultChannel()` sets `position_precision = 13` on the primary
channel, with the comment *"default to sending location on the primary
channel"* — so a stock Meshtastic node broadcasts its position at about 5.8 km
out of the box. Ours is off until somebody turns it on. That is a real
divergence and worth knowing: a user arriving from Meshtastic will expect their
position to be shared and will find it is not.

---

## 7. Storage

**Done for configuration.** `/store/mesh.cfg`, text, one `key = value` per line,
PSKs in base64 exactly as every Meshtastic app shows them — not a protobuf blob,
because this file is the one thing a person may need to read or repair by hand
when a radio will not talk to the mesh, and `AQ==` beside a channel name is a
diagnosis where `0x01` in a hex dump is a puzzle. Parsing and formatting are
pure string functions with no dependency on `os_store`, which is what makes them
host-testable.

Three behaviours worth stating because they are decisions, not details:

- **A bad line is counted and skipped, never fatal.** Refusing a whole
  configuration over one unreadable line strands a device with no way back. The
  count is returned so a caller can say the load was not clean rather than
  pretend it was.
- **`mesh_config_format()` never truncates.** A half-written config would load
  as a perfectly valid one with channels missing, which is worse than no file.
- **Position off and precision 0 are one fact**, reconciled on load. Two
  switches for one thing is how a device ends up broadcasting a location its
  owner turned off.

And the coupling that fell out of building it: **changing the preset changes the
default channel's hash**, because an empty channel name resolves to the preset's
name. `mesh_config_reprepare()` exists to make forgetting that hard; the
round-trip test found it before the hardware would have.

The node number follows `NodeDB::pickNewNodeNum()` — bytes 2..5 of the MAC,
big-endian — and is persisted rather than recomputed, because everyone else's
node list is keyed on it and a node that changes number appears to the whole
mesh as a second, ghost node.


- **Configuration → internal flash** (`/store`), beside contacts and the
  calendar. Survives a missing card and a reflash.
- **Data → microSD**: messages, NodeDB, positions. The app therefore sets
  `.needs_sd = true` and explains itself when there is no card.

The NodeDB is rewritten often. It must be written **to a temporary file and
renamed**, not updated in place, or one power cut takes the whole node list —
the same rule `os_store_write` already follows for the internal partition.
**Done**, and the list is text for the same reason the config is: a node list
that will not load is exactly the thing somebody wants to look at, and a
half-written line costs one node where a truncated struct array costs the file.
The name goes **last on the line** because real Spanish node names contain
spaces and emoji.

Loading **prunes as it goes** — the file is the only place a month-old node
survives a reboot — and is skipped when the clock is not yet trustworthy, or a
device that has not synced since boot would decide everybody is ancient. Lines
from the file go through the same `mesh_nodedb_heard()` as packets do: **a file
is a packet somebody could have edited**, so node 0, the broadcast address and a
99-hop entry are rejected or clamped identically.

**Messages are one file for every conversation**, not one per thread. LoRa
traffic is rare — a busy Spanish channel is a few messages an hour — so a single
file with a conversation key per line stays small, loads in one read, and makes
"delete this conversation" a rewrite rather than a directory walk. Same
write-and-rename, same month-long prune, same "a file is a packet somebody could
have edited".

Two details that are not obvious:

- **Text is escaped.** A message can contain a newline: the keyboard has a
  newline key. A raw one would split a message into two lines, the second of
  which would fail to parse and vanish. Backslash too, or unescaping would eat
  it. There is a test carrying both plus an emoji.
- **A message left SENDING does not reload as SENDING.** Nothing is retrying it
  — the device was switched off — so it comes back UNACKED. Reloading it as
  in-flight would show a spinner that can never finish, which is the opposite of
  what the gate asks for.

**M4's gate is met at the model level.** Three outgoing states, not two:
SENDING while attempts remain, DELIVERED on an acknowledgement, UNACKED when
they run out. A late ack does not resurrect a message already given up on, and a
duplicate ack is ordinary mesh noise rather than an error — both would otherwise
make the screen flicker between states. The screens are what is left.

### exFAT: not supported, and not going to be

**ESP-IDF 5.5.4 cannot mount exFAT at all.** Verified rather than assumed:
`FF_FS_EXFAT` is hard-set to `0` in the FatFs the IDF vendors
(`components/fatfs/src/ffconf.h`), and there is **no Kconfig option** to turn it
on — `grep EXFAT components/fatfs/Kconfig` returns nothing. Long filenames, its
prerequisite, we do have.

The consequence is concrete and will bite: **cards over 32 GB ship formatted
exFAT**, because that is what the SD Association specifies for SDXC and what
Windows and macOS produce by default. So a new 64 GB card does not mount, and
today that is indistinguishable from no card at all — which sends somebody
looking for a second card or a broken slot.

Three ways out, in order of cost:

1. **Say so.** When mounting fails, read sector 0 and look for the `EXFAT `
   signature at offset 3; if it is there, the message is "this card is exFAT,
   format it as FAT32" instead of "no card". Cheap, and it turns a dead end into
   an instruction. This is the one to do.
2. **Vendor FatFs** with `FF_FS_EXFAT 1` instead of using the IDF component.
   That is taking ownership of a filesystem driver, and it would need
   `FF_LBA64` too.
3. **Wait for upstream.** Espressif have not enabled it, and exFAT stopped being
   patent-encumbered in 2019, so the reason is probably code size rather than
   licensing.

**Decided: FAT32 only.** Vendoring a filesystem driver to support a format
Espressif have chosen not to ship is not a trade worth making for this project.
What is worth doing is option 1 — detect it and say so — so that a 64 GB card
out of the box produces "this card is exFAT, format it as FAT32" instead of
"no card", which is the message that sends somebody looking for a broken slot.
Not built yet.

---

## 8. Where the app goes

**Called "Meshtastic"** — it is the name of the network it joins, and calling it
anything else would leave people wondering whether it interoperates.

Home currently ships five rows of four, the last being the radios and system:
`remoteid · ble · wifi · settings`. Meshtastic is a radio app and belongs in
that row, which means Settings moves to a sixth row on its own.

That is the honest cost and it is the right trade: Settings is the one app
people open deliberately rather than reach for, so its position matters least,
and a lone icon on the last row is a cosmetic problem where putting Meshtastic
anywhere else is a comprehension problem. As with Contacts, anyone who has
arranged their own Home keeps that arrangement — the stored order is a list of
app ids, so only a device that has never been rearranged sees the shipped order
at all.

---

## 9. Tranches

| | What | Gate |
|---|---|---|
| **M0** | ✅ **Done.** Colour emoji set, `lv_imgfont` binding, picker on the keyboard's `USER_2` page | A note shows ❤️ as one glyph, 👍🏽 as 👍, and an emoji we do not carry as a box |
| **M1** | 🟢 **code complete, gate open.** The `mesh_phy` seam, the header, PSK expansion, channel hash, the nonce, the cipher, the `Data` codec, whole-frame build/parse and the flood router — all host-tested. The NodeDB moves to M4, where the node list it feeds is built. **The gate still needs captured packets** (see below) | **Host**: decrypt and decode known-good captured packets; round-trip a text message through the encode path |
| **M2** | `mesh_phy_sx1262` on `InitSx1262()` + Semtech's `sx126x_*`, duty-cycle accounting from `sx126x_get_lora_time_on_air_in_ms`, config applied | **Hardware**: exchange text with a stock Meshtastic node on SFNarrow |
| **M3** | 🟢 **code complete, both gates met.** The preset table, persisted config, node identity from the MAC, the radio screen (region, preset with derived parameters, hop limit, TX power, role), position broadcasting with movement, and joining and sharing by QR through `os_codeinfo` — which describes a scanned code and waits for an explicit tap. The channel browser is built too: eight slots, each saying whether its key is the published default, one of your own, or absent — which is what decides whether a channel is private at all. No editor, because a channel is joined from a QR and hand-typing base64 is how people end up on a mesh they cannot reach | Config survives a reboot ✅; a scanned channel QR joins the right slot without touching the primary ✅ |
| **M4** | 🟠 **the app exists.** Conversations and the node list, on the model built below — history with acknowledgements, NodeDB with favourites and a monthly prune, and the notification reference that opens the right conversation. Conversations, threads, the node list and node detail are on screen, with pinning. **Left: sending** — the UI has nowhere to hand a message until `mesh_phy` has a radio behind it, which is M2 | A message with no ack is visibly unacknowledged ✅ — green *entregado*, red *sin acuse*, and the reason underneath |
| **M5** | 🟢 **done.** Maps draws the node layer from the same NodeDB the app uses — green dots, amber for a favourite, nodes with no position skipped rather than put on null island. A layers button opens a sheet with Aircraft and Mesh nodes, and the note that a layer only controls what is drawn. Tapping a node puts it on the map's card (name, `!number`, battery, hops, RSSI) with a button into the app's node detail, and the card closes by tapping the map off it or by its X | A layer switched off stops being drawn and changes nothing about the radio ✅ — verified by counting the drawn dots with the switch on and off |

M1 is the majority of the work and **none of it needs hardware**, which is the
whole reason the seam in §1 comes first.

### 9.2b Checked against two outside sources

#### The community configuration generator

[meshtastic.es's generator](https://meshtastic.es/docs/generador-configuracion) was
asked for SFNarrow, Madrid, regional, and its URL fed to `mesh_url_decode()`
unchanged:

```
https://meshtastic.org/e/#ChESAQEaCFNGTmFycm93KAEwARIYCAAYPiAHKAU4A0ADSAFoAXWNZ1lEyAYB
```

Everything came out as the page describes it: one channel named `SFNarrow`, PSK
one byte `0x01`, `use_preset=false`, spreading factor 7, coding rate 5, region 3
(EU_868), hop limit 3. The bandwidth decoded as code **62 → 62 500 Hz**, which is
the rule §3 pinned from `bwCodeToKHz()` — reading that field as 62 kHz would have
put us 800 ppt off and decoded nothing. This is the second foreign vector the
URL codec has, and the first produced by a generator rather than a test suite.

**One field is decoded and then dropped: `override_frequency`.** The generator
sets 869.617 98 MHz explicitly rather than relying on slot arithmetic. We parse
it into `mesh_url_t.override_freq_mhz`, and nothing reads it — `mesh_url_join()`
does not carry it into `mesh_config_t`, which has no field for it. Our own slot
arithmetic lands on 869.618 75 MHz, 0.77 kHz away, which a 62.5 kHz LoRa receiver
tolerates comfortably; so this is not "we cannot talk to them". It is a sender's
explicit instruction being silently discarded, and the next URL that sets a
frequency our arithmetic does not agree with would put us quietly on the wrong
one. **Open, and named here rather than left in a struct.**

#### The best-practice guide

[meshtastic.es/docs/buenas-practicas](https://meshtastic.es/docs/buenas-practicas),
against what this firmware ships:

| Guidance | Was | Now |
|---|---|---|
| Hop limit 3, never 7 | 3 | unchanged ✅ |
| CLIENT_MUTE for personal and indoor nodes | CLIENT — Meshtastic's own default | **CLIENT_MUTE** |
| Mobile position: 1800 s minimum, smart position off | smart on, 300 s floor | smart on, **1800 s floor** |
| Device metrics 43200 s | 1800 s (dormant) | **43200 s** |
| Environmental metrics off | off | unchanged ✅ |

Two deliberate departures, both recorded rather than glossed:

- **The role default now differs from Meshtastic's.** This is a handheld with a
  whip antenna that lives in a pocket, which is the exact shape the guide asks
  to mute; a node repeating from inside a bag spends its battery and everyone's
  airtime relaying packets it barely heard. The setting is one tap away and the
  screen argues both sides, so a rooftop install is a deliberate change.
- **Smart position stays on.** The guide says disable it for mobile nodes; the
  1800 s floor reaches the same ceiling — at most one position per half hour —
  while keeping the part that beats a timer, which is that a node sitting still
  says nothing at all.

### 9.2c Direct messages are NOT private, and that is our gap

The app has always said direct messages are encrypted with the channel key
rather than the recipient's. That is accurate for what is built, and it is the
**pre-2.5 Meshtastic behaviour**.

[Meshtastic 2.5.0](https://meshtastic.org/blog/introducing-new-public-key-cryptography-in-v2_5/)
changed it. Each node generates an X25519 key pair on first boot and publishes
the public half in its NodeInfo; a direct message is then encrypted and
authenticated with **AES-CCM** under a key derived from the sender's private key
and the recipient's public one, with four extra bytes of nonce. Only the
recipient can read it. Before 2.5, in the project's own words, *anyone in the
channel could read all your direct messages*.

So the true statement about this firmware is sharper than the one the screen was
making:

- A direct message here is readable by **everyone on the channel it went out
  on**.
- On the default channel, whose key is published, that is **everyone**.
- Real Meshtastic has not had this weakness since 2024, so a user comparing us
  to their T-Deck is comparing against something stronger.

### The wire format, read out of the firmware

`mesh_pkc` implements it. Every number below is from meshtastic/firmware's
`CryptoEngine.cpp`, not from memory, because the two ends produce different
ciphertext if any of them is wrong and neither notices until nothing decodes:

| | |
|---|---|
| Key agreement | X25519, then **SHA-256 of the shared point** — the raw point is never the key |
| Nonce | a 16-byte buffer of which **only the first 8 are used**: packet id (LE u64) at 0, sender node at 8, and the extra nonce at **4**, overwriting the packet id's high half when non-zero |
| AEAD | AES-CCM, 32-byte key, 8-byte nonce, **no associated data**, 8-byte tag |
| Trailer | ciphertext ‖ tag(8) ‖ extra nonce(4); the decoder reads it at `len - 12` |

**The sender's node number never reaches the cipher.** It is written at offset 8
and AES-CCM is handed eight bytes, so nonce uniqueness rests entirely on the
packet id's low 32 bits and the extra nonce — which is presumably why the extra
four bytes exist at all, since 32 bits alone would collide well within a
device's life.

Three foreign vectors hold it down: RFC 7748 §6.1's key exchange (Alice's and
Bob's keys and the secret they must agree on), the same document's clamping
rules, and SHA-256 of the RFC's shared secret. Byte order is X25519's classic
bug — mbedTLS is big-endian, X25519 is little-endian — and a reversed
implementation returns 32 perfectly plausible bytes that agree with nobody. Only
somebody else's vectors catch that.

Two things were found while writing it. `mbedtls_ecp_mul` **refuses to run on a
Montgomery curve without an RNG** and fails rather than skipping the blinding,
which surfaced as the RFC vectors coming back as uninitialised stack. And the
first "a third party cannot read this" test failed because it flipped bit 0 of a
private key — which clamping erases, so the third party derived the identical
key. That is the clamp working, and it now has an assertion of its own.

### The plumbing, and what the screen now says

- **The key pair lives in `mesh_config`**, private half only — the public one is
  derived, because a stored pair can disagree with itself. Written as hex and
  refused whole if it is short or malformed: half a key is not a key, and
  adopting one means every peer encrypts to an identity nobody can decrypt to.
  **In plain text, same debt as the Wi-Fi passwords, and worse** — this key
  opens every direct message ever sent to this node.
- **Peers' public keys live in the NodeDB, and persist to the card.** That is not
  a nicety: without persistence every reboot forgets every key and the next
  direct message silently falls back to channel encryption, readable by
  everyone, with nothing on screen having changed. A privacy downgrade nobody is
  told about is the worst shape this bug can take.
- **A second, different key for a number we already know is REFUSED.** A node
  does not change its key in normal operation, so a new one is either that node
  factory-reset or somebody standing in the middle — and the two are identical
  bytes. Taking the new one silently would make the second case free.
- **The thread screen stopped generalising.** It used to say what Meshtastic can
  do and we cannot; it now says what is true of *this* conversation: green and
  "encrypted with this person's own key" when the NodeDB has one, or the three
  orange lines when it does not — no key yet, channel-encrypted, and on a
  published-key channel, hidden from nobody.

**Still to build:** the send path calling `mesh_pkc` — which is M2-blocked
anyway, since nothing can transmit — and NodeInfo carrying the public key over
the air. The crypto, the storage and the screens are done; nothing has yet put a
PKC packet on a wire because there is no wire.

**This is phase 6v2 in the ROADMAP, committed rather than wished for**, with PKC as its first item; multi-channel and telemetry ride along because they touch the same code.

The thread screen now says all three, including whose gap it is. **PKC moves out
of the backlog and becomes the named prerequisite for calling direct messages
private.** Until it exists, the honest description of this feature is "addressed
to one person", not "private".

### 9.3 What M5 was actually checked against

The node dots were not accepted because dots appeared. Their screen positions
were predicted from the seeded coordinates and the projection — the favourite
was expected at (186, 510) in portrait — and the rendered frame put it at
(186, 511). That is the check that catches a projection that is plausible but
wrong; counting dots is not. The layer switch was checked the same way: five
node clusters on screen with it on, exactly one left with it off, and that one
is the legend dot inside the sheet itself.

Two things were found by looking rather than by building:

- **The card had no way out.** It could be opened by a tap and, from Remote ID,
  by another app handing an aircraft over — and then it stayed. Tapping the map
  off it now dismisses it, which is what maps do and costs no chrome, and an X
  makes that visible for the case where nobody tapped anything to summon it.
  Taps that land ON the card are excluded, or touching it would dismiss it; a
  pan cannot dismiss it either, which was the risk worth checking and was.
- **Maps never loaded the node list.** It drew from `mesh_nodedb`, which nothing
  populated unless the Meshtastic app had already been opened. On a fresh boot
  the layer was empty, and an empty layer looks exactly like a quiet mesh.
- **A use-after-free in Settings, older than M5.** The smoke sweep died with
  SIGSEGV in landscape Settings — on a clean tree too, which is how it was ruled
  out as M5's. `settings_mesh_detail()` keeps eight pointers into its own
  screen, `os_view_pop()` frees that screen without telling anyone, and the
  second visit called `mesh_pos_sync()` on the first visit's dropdown.
  AddressSanitizer named it in one run, after guesswork had already produced two
  fixes that changed nothing. `sim/` now takes a `build-asan` configuration:

  ```
  cmake -S . -B build-asan -DCMAKE_C_FLAGS="-fsanitize=address -g -O1" \
        -DCMAKE_EXE_LINKER_FLAGS="-fsanitize=address"
  ```

---

## 9.1 What M1 has, and the one thing its gate still lacks

Built and host-tested (`test/host/test_meshtastic.c`), every expected value read
out of the firmware at tag **v2.7.26.54e0d8d** rather than from documentation:

- the **16-byte header** — `src/mesh/RadioInterface.h`, whose struct carries the
  comment "has to exactly match the wire layout". Packed and parsed byte by
  byte rather than memcpy'd, so the format is stated in code and cannot drift
  with a compiler flag;
- **PSK expansion** — `Channels::getKey`. The stored PSK is *not* the key: a
  single byte is an index into the published default key, so the ubiquitous
  `AQ==` means "the default key unchanged" and index 2 bumps only its **last**
  byte;
- the **channel hash** — `Channels::generateHash`, an XOR of the name and the
  *expanded* key. The primary channel's name is stored as `""`, so a channel
  actually named "Default" does not hash like the default channel;
- the **AES-CTR nonce** — `CryptoEngine::initNonce`: the packet id as a
  little-endian **uint64** (the wire field is 32 bits; the top four bytes are
  zero), then the node number, then four zero bytes that are the counter.

Each of those was checked with a negative control — the header written
big-endian, the PSK index bumping the first byte, the nonce writing the id as a
uint32, the cipher calling `setkey_dec` instead of `setkey_enc`, the nonce
replaced by zeros — and the suite fails on every one. Every one of those mistakes still
round-trips against itself, which is exactly why a round-trip test would have
passed and meant nothing.

### Protobuf, hand-written rather than generated

Meshtastic uses **nanopb**, which is not in the Espressif registry — checked —
so taking it would mean a sixth vendored dependency plus a Python code generator
in the build. ESP-IDF does ship `protobuf-c`, but that needs `protoc-c`
installed and allocates freely on the heap.

Against that, the surface required is small and flat: `Data`, the payload of
every channel message, is **nine scalar fields with no nesting**, and the rest
of v1 is the same shape. Protobuf's wire format is deliberately simple and,
crucially, self-describing enough to skip what it does not recognise — a field
from a newer firmware is stepped over by wire type, which is the property that
makes a targeted reader safe rather than brittle.

So `mesh_proto.c` is ~200 lines, allocates nothing, and keeps the host suite
dependency-free. **The risk being accepted is interoperability**: a generated
codec cannot get a field number wrong and this can. It is pinned field by field
against `meshtastic/protobufs` **v2.7.26**, tested against hand-computed wire
bytes, and fuzzed with 200 000 random buffers under ASan and UBSan.

*One finding worth keeping.* A negative control — deleting the bounds check in
`mesh_pb_bytes` — did **not** fail the suite, twice over. First because a failed
decode left `out` holding a payload pointer and a length taken from the wire,
which run past the caller's buffer, and nothing in the tests dereferenced it, so
not even the sanitizers saw it; the decoder now scrubs its output on every
failure path. Then because the check turned out to be *redundant* inside
`mesh_data_decode` — the reader's end-of-buffer test catches it afterwards — so
the exposure lives one layer down, in the public `mesh_pb_bytes`/`mesh_pb_skip`
primitives, and that is where the test now sits. Both times the control found a
real hole in the tests rather than in the code; the second time it showed the
test had been aimed at the wrong layer entirely.

### Whole frames, and the flood router

`mesh_msg.c` is where the pieces meet: build a frame from a `Data`, or take one
apart. Receiving is not obvious and is worth stating, because it is not
"decrypt with the channel key" — the header carries a one-byte channel **hash**,
collisions are expected, so a receiver walks every configured channel whose hash
matches, decrypts a **copy** with that key, and asks the protobuf parser whether
the result makes sense. The first channel that yields a parseable `Data` wins.
Decrypting in place would corrupt the frame for the second attempt, which the
tests check with a deliberately colliding decoy channel.

Which means **a successful decode proves very little**. A wrong key produces
plausible rubbish and the only thing between rubbish and acceptance is whether
it happens to parse. Nothing above that layer may treat "it decoded" as "the
sender is who the header says" — that is the PKC work listed as v2.

`mesh_router.c` is the flood router, and the failure it guards against is not a
wrong answer but a **storm**: two nodes in range of each other bouncing one
message back and forth until the hop limit expires, on a channel with a 10 %
duty cycle. What prevents it is that every node remembers what it has already
seen, so the tests are mostly about the *second* sighting of a packet. Three
things there are easy to get wrong and each has a test with a negative control:

- a packet's identity is **(from, id)**, not either alone — two nodes may pick
  the same packet id and that is not a duplicate;
- **`hop_start` is not touched when relaying.** It records what the original
  sender allowed, and overwriting it makes every later receiver compute zero
  hops travelled, for the whole mesh;
- **CLIENT_MUTE is checked last, not first.** A muted node still has to record
  what it saw, or the app shows the same message once per neighbour that
  repeats it.

**The gate is not met yet, and the reason is worth stating.** It asks to
"decrypt and decode known-good captured packets", and we have none. Nothing
above is verified against a real transmission — only against the source that
produces them. A transcription error shared with no one would still pass. Either
a capture from a real node or a byte-exact vector from the firmware's own test
suite has to arrive before M1 can be called done.

## 9.2 Evidence from a real device

Screenshots of `client.meshtastic.org` driving a **LILYGO T-Deck Plus** on
firmware `2.7.26.54e0d8d`, with 107 nodes in its list. This is the first look at
the thing we are interoperating with rather than at its source code, and it
settles several open items — and contradicts two.

### What it confirms

- **Eight channel slots**, and the first three named (`SFNarrow`, `Iberia`,
  `Madrid`) with the rest `Cnl 3`…`Cnl 7`. Matches `MESH_CHANNEL_SLOTS`.
- **"Longitudes PSK soportadas: 256-bit, 128-bit, 8-bit, Vacío (0-bit)"** —
  exactly the four forms `mesh_key_expand()` implements, including the 8-bit
  index.
- **"Un nombre único para el canal <12 bytes, dejar en blanco por defecto"** —
  the 12-byte limit and, more importantly, *blank means default*, which is the
  empty-name rule that the channel hash turns on.
- **Long name 1–40 characters, short name 2–4.** Ours are 40 and 5 (4 + NUL).
  The **minimum of 2** is enforced now: a one-character entry is refused and
  said, rather than stored. Both names are editable in Settings — an earlier
  version showed the long one read-only and the short one not at all, which
  meant a device could only ever be on the mesh as "Meshtastic 1d02".
- Channel role is `PRIMARY` / `SECONDARY` / `DISABLED`, "only one PRIMARY
  allowed", and device telemetry goes out on the primary.

### What it contradicts

- **The bandwidth field is a CODE, not kilohertz.** The LoRa screen of a device
  running SFNarrow shows **62**, and `bwCodeToKHz()` maps 62 → 62.5 kHz (also
  31→31.25, 200→203.125, 400→406.25, 800→812.5, 1600→1625). `mesh_url.c` was
  reading it as kHz; reading 62 as 62 000 Hz is 800 ppt off and decodes nothing.
  Fixed, with a test, and the field renamed `bandwidth_code` so the mistake
  cannot be made again by reading the struct.
- **Position broadcast defaults were far coarser than ours.** The device ships
  with a **7 200 s** (two hour) interval; ours was 900, which was invented here
  and eight times the airtime. **Aligned.** And it has **smart position** — send
  after moving 100 m, no more often than every 300 s — which is a better idea
  than a fixed timer on something that spends hours stationary. **Built**
  (`mesh_position_should_send()`), with three details that are the whole point:
  the **floor** is checked before the distance, or a brisk walk transmits
  continuously; the distance uses the **cosine of the latitude**, without which
  east-west movement is overstated by 23 % at Spanish latitudes and the trigger
  fires early; and a clock that jumps **backwards** — an SNTP step, a GNSS fix
  correcting the RTC — must send rather than wrap into "never again" and take
  the node silently off the map until reboot.

### What it adds to the node list

The real list carries columns we had not planned: **hardware model**
(`T_DECK`, `HELTEC_V3`, `TRACKER_T1000_E`, `SEEED_SOLAR_NODE`…), **MAC
address**, an **encrypted** padlock per node, and **SNR shown as dB *and* a
percentage**. Hops read as "2 Saltos away"; the map's node card shows "1 Salto"
with a distance in metres, a favourite star, and "Heard hace 12 días". The map
has a **filter** button beside the layers button, and the layers button carries
a **count badge**.

### And the emoji question, answered

§5.2 has been carrying "confirm the set against real Spanish traffic" as an open
item since M0. The node list answers it: real names include **AGILA 🚐**,
**Owl 🦉 Trafic 🚐**, **MU_JJP1🏔️🌍☀️**, **Gardoqui Solar ☀️✏️**.

Two things follow. **Emoji appear in node names, not only in messages**, so they
are needed in the node list and on the map — which the global font fallback
already gives us. And **four of the observed glyphs are not in our 45**: 🚐 van,
🦉 owl, 🌍 globe, ✏️ pencil. 🏔️ and ☀️ are. That is the first real evidence
about the set, and 🚐 in particular looks like a convention for a mobile node.
**Done, as a second picker page.** `GROUPS2` in `tools/gen-emoji.py` adds 45
more on `USER_3`, stepped to with an arrow in the same place on both pages —
ninety glyphs on one screen is a search, not a choice, and a picker you have to
read is slower than the keyboard it was meant to save you from. Page 1 is what a
mesh conversation needs; page 2 is hands, more faces, animals, vehicles and
objects, and the four observed glyphs open their groups: 🚐 leads transport, 🦉
leads nature, 🌍 and ✏️ lead objects.

**Cost:** 91 glyphs at two sizes is **295 KB** of pixels, and the firmware went
from 2.44 MB to 2.62 MB — 75 % of the app partition still free. That is the
largest single thing in this OS that is not code, and it buys a picker nobody
has to scroll.

## 10. Still to settle

1. The stock EU868 preset table, pinned against a named Meshtastic version.
2. Whether the driver's RadioLib path exposes the SX1262 high-power PA, and the
   real conducted power at each setting.
3. Whether `mesh_phy` needs a second entry point for the LR1121's different
   command set, or whether RadioLib hides that difference completely.
4. The emoji set. **Partly answered** by §9.2 — real Spanish node names use
   🚐 🦉 🌍 ✏️, none of which we carry. The 45 in §5.2 are built and on screen; adding or
   removing one is an edit to `GROUPS` in `tools/gen-emoji.py` and a regenerate,
   because that list emits both the images and the keyboard palette.
5. **Captured packets.** Everything in M1 is verified against the source that
   produces packets, not against a packet. *(One exception now exists and it is
   worth naming: `test_mesh_url.c` decodes a link taken verbatim from
   Meshtastic-Apple's own test suite — a string another implementation actually
   emitted. That is the only evidence in this phase that catches a mistake we
   and our own tests would share, and the packet path still has no equivalent.)* This is the one thing M2 must bring
   back before any of it can be called interoperable. The 43 in §5.2 are built and on screen; adding or
   removing one is an edit to `GROUPS` in `tools/gen-emoji.py` and a regenerate,
   because that list emits both the images and the keyboard palette.
