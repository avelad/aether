# Store

**Included with Aether**

**Needs:** microSD · Internet

Installs apps on the microSD over the network, without a computer.

![Store in portrait](../images/apps/store-portrait.png)
![Store in landscape](../images/apps/store-landscape.png)

## What it does

- Lists every app with what it does and what it needs, by category.
- Says whether an app can run on your board and, if not, why.
- Checks every download before installing it.
- Updates one app or all of them, and uninstalls after asking.

## Good to know

- It only installs apps signed with a key the system trusts.
- Without a network it still lists and uninstalls the apps you have.

## What it needs

Apps can also be installed [from this
site](https://avelad.github.io/aether/device/#apps).

## How it works

The Store installs the published external apps
([EXTERNAL-APPS.md](EXTERNAL-APPS.md)) onto the microSD over the network,
without a computer. It reads the same catalogue the web store does
([FILE-SERVICE.md §7](../FILE-SERVICE.md#7-the-web-page)) and puts each
package where the loader finds it, so Home shows the app as soon as it lands.

Code: `components/app_store` (the screen and the worker),
`components/store_catalog` (the catalogue reader, pure C),
`os_fetch_text()` and `os_appload_check()`.

## 1. The catalogue

The site publishes `device/catalog.txt` beside `device/catalog.json`
(`tools/web/catalog.mjs`, `catalogText()`), and `npm run web` serves it at
the same address. It says what the JSON says in the form `update.txt` uses: one
`key=value` a line, each app's keys prefixed with its id. The device needs no
JSON parser, and the reader is a page of C pinned by
`test/host/test_store_catalog.c`.

```
format=1
categories=games,utilities,radio,nfc,infrared,media
walkie.version=1.1.0
walkie.api=1.0
walkie.name=Walkie Talkie          or walkie.name.<lang>, one a language
walkie.desc.es=Habla con ...       likewise
walkie.color=#31d35a
walkie.category=radio
walkie.requires=walkie
walkie.uses=gps,internet           what it opens without
walkie.file=apps/walkie.aeapp      relative to catalog.txt
walkie.size=104130
walkie.sha256=<64 hex>
walkie.icon=apps/walkie.png        with icon_size and icon_sha256
```

- A key the reader does not know is skipped, so the publisher can add one.
  A `format` above 1 is refused with "this store needs a newer Aether".
- An app without its version, API, file, size or SHA-256, or with a value that
  does not read, is left out. An icon without its size and hash is no icon.
- A name or description too long for the device is cut at a character
  boundary.
- At most 64 apps; the catalogue text may be up to 64 KB.

The URL is `CONFIG_APP_STORE_CATALOG` (`components/app_store/Kconfig`), by
default `https://avelad.github.io/aether/device/catalog.txt`. Package and icon
paths are relative to it. The simulator takes `AETHER_STORE_CATALOG` from the
environment.

## 2. What each app shows

| State | Row | Detail |
|---|---|---|
| Not on the card, runs here | **Install** | Install |
| On the card, catalogue newer | **Update**; counted in the updates card | Update |
| On the card, same or newer | *Installed* | Open |
| Built for a newer API | *Not compatible*, "Needs a newer Aether" | the same, no button |
| Requires a capability this board lacks | *Not compatible*, "Needs: nfc" | the capability chips, missing ones in red |

The detail lists the capabilities the app needs and, under *Also uses*, those
it opens without (the manifest's `uses`; one the board lacks is grey), so that
an app reaches the internet or the position is known before installing it.

`internet`, `lan` and `server` are said in words instead of chips, in a card of
their own, **On the network it can**: *Connect to the internet*, *Use your local
network* and *Accept connections*, each with a line that says what that means,
the last in amber. An app that names none has no such card. The words are the
manifest's and there is nothing to switch: the firmware holds the app to them
(EXTERNAL-APPS §14).

**An update that asks for more** than the installed version marks those rows
**New**. Its button in the list opens the app's page instead of updating, and
**Update all** and its count leave it out, so it is only installed from the page
that shows what it asks.

Versions compare as the web store compares them (`compareVersions` in
`aeapp.js`): the first three numbers, anything after `+` or `-` ignored. The
installed version is the manifest's, from `os_appload_installed()`.

Chips filter by category: All, then each category that has apps, in the
catalogue's order; a category this firmware has no words for shows its id.
**Update all** queues every app with an update. In portrait it sits in a card
under the chips; in landscape it is a pill beside them.

## 3. Installing

One worker task does the network and card work for as long as the device
runs. An install keeps going after the person leaves the Store; Home picks the
app up when it lands.

1. `os_fetch_file()` downloads the package to `/sdcard/apps/.store/<id>.aeapp`
   (through a `.part`), refusing it unless the length and SHA-256 are the
   catalogue's.
2. `os_appload_check()` checks it the way opening it would: the signature
   against the keys built into the firmware, then that its manifest names this
   app and that it carries code.
3. The installed package moves to `.store/<id>.old`, the new one takes its
   place in `/sdcard/apps`, and the old one is deleted. If the move fails, the
   old one goes back.
4. `os_appload_rescan()` runs under `os_ui_lock()` (the worker runs below
   LVGL's priority). Home and the Store show the new app or version.

A name starting with `.` is not an app to the loader, so `.store` holds
downloads and the icon cache without appearing on Home. Icons are fetched
after the list is drawn, one at a time, and kept there. A cached icon of the
right length is reused.

A download can be cancelled from the detail view. The signature check cannot.
A refusal is said in the row and the detail, in red:

| Cause | Text |
|---|---|
| no network | No internet connection |
| no answer, or not 200 | The store did not answer |
| length or SHA-256 differs | The download arrived damaged. Try again. |
| unknown key | Signed by a key this Aether does not trust. Not installed. |
| signature does not match | The signature does not match the contents. Not installed. |
| not a package, wrong id, no code | Not a valid app package |
| card write or rename | Could not write to the microSD card |

A refused package is deleted and the installed one stays.

## 4. Installed apps, and no network

Two tabs: **Catalogue** and **Installed (n)**. The Installed tab lists the
apps on the card from the loader (`os_appload_info()`), not from the
catalogue, so it works with no network and with a store that does not answer.
Each row has its icon, version and size; when the catalogue has a newer
version the caption says so.

**Uninstall** asks first ("Uninstall Walkie?", deleted from the card and off
Home, installable again from the store), then `os_appload_remove()` deletes
the package and rescans. A development directory is uninstalled the same way:
its caption says *Development folder*, the question says its folder and every
file in it go, and the whole directory is deleted. An app the worker is installing shows
*Installing…* instead, and the app that is open is never removed. A delete the
card refuses is said in red above the list.

The only gate is `needs_sd`. Without a network, or when the catalogue URL
does not answer, the Catalogue tab says why with **Try again**, and the
Installed tab works as always. Each visit reads the catalogue again, unless
an install is still running from the one on screen.

## 5. Checked

On V1 over Wi-Fi, against a catalogue served from the LAN, with a build that
also trusted a test key so a newer Walkie could be signed for the test:

- the catalogue and three icons loaded;
- Walkie updated from 1.0.0 to 1.1.0, about 2 s from the request for its
  50 KB package to the rescan;
- a package signed by an untrusted key and a tampered one were refused, and
  the installed apps stayed as they were.

In the simulator against `npm run web` with test packages, on both panels and
in both orientations:

- list, chips, icon from the catalogue;
- install, with Home showing the app after the rescan;
- update from 0.1.0 to 0.2.0 with Update all;
- an untrusted package and a tampered one, both refused with their text and
  nothing left on the card;
- with the network off: the Catalogue tab's error, the Installed tab, and an
  uninstall through its confirmation, after which the app left the card,
  Home and the list;
- `--smoke` and `--audit-fonts`, which reported nothing for the Store.

Not yet run against the Pages catalogue: no app is published there yet.
