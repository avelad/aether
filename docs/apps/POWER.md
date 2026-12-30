# Power

**Included with Aether**

**Needs:** Nothing

Switches the device off or restarts it. V1 has no power button, so this is the
way to do it.

![Power in portrait](../images/apps/power-portrait.png)
![Power in landscape](../images/apps/power-landscape.png)

## What it does

- Asks for a second tap before switching off.
- Leaves the microSD safe first.

## Good to know

- Not available while an update is being written.

## How it works

Status: [Phase 0](../ROADMAP.md#phase-0--platform-build-and-bring-up).

The card is unmounted before the power goes. On V2 and the AIR a restart is a
full power cycle that lets the rails discharge. The menu is `os_powermenu`.
