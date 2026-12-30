# Settings

**Included with Aether**

Everything you can adjust, in five sections.

![Settings in portrait](../images/apps/settings-portrait.png)
![Settings in landscape](../images/apps/settings-landscape.png)

## What it does

- **Connections**: airplane mode, Wi-Fi, Bluetooth, Remote ID, Meshtastic,
  antennas, Ethernet and the makers and aircraft databases.
- **Display & sound**: brightness, screen-off time, rotation, sound, vibration
  and notifications.
- **Security & preferences**: lock screen and PIN, keyboard, language, date and
  time, Home and wallpaper.
- **Location & maps**: GPS and map tiles.
- **System**: battery, sensors, storage, background services, about and factory
  reset.

## Good to know

- There are no accounts and no backup.
- A factory reset erases the settings, never the files.
- A microSD in exFAT cannot be used until it is FAT32. *Storage* formats it, and
  that deletes everything on it.
- V2 and the AIR do not show the battery's details yet.

## How it works

- A control that the control centre also has follows it live, and the other way
  round.
- Settings that need a network, a radio or a card say what is missing before
  the tap. The antennas entry is V1 only, and the aircraft database needs an
  LR2021.
- Forms have a draft: the device name, the map provider and the language change
  only with their button. Rotating keeps the draft, and a save that fails leaves
  the value in use as it was.
- Adding or changing a PIN asks for the six digits twice; removing it asks for
  the current one. A failed save keeps the active PIN.
- GPS diagnostics restart the receiver in one of four ways; the factory one asks
  twice. Opening the page does not switch the receiver on.
- Managing the card from a computer, by USB or Bluetooth, and its permission are
  in [File service](../FILE-SERVICE.md).
- A factory reset opens the first-time setup after the restart. Files on the
  card and in internal storage stay.
