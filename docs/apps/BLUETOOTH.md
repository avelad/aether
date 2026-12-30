# Bluetooth

**Included with Aether**

**Needs:** Bluetooth or Remote ID

**Optional:** microSD

The Bluetooth devices around you and what they say about themselves.

![Bluetooth in portrait](../images/apps/ble-portrait.png)
![Bluetooth in landscape](../images/apps/ble-landscape.png)

## What it does

- Recognises beacons, trackers, Apple, Google, Microsoft, Xiaomi and Tuya
  devices, and names the maker.
- Shows the signal and an estimate of the distance.
- Sorts, and filters by connectable, identified, named or near.
- Connects to one device, when you ask, to read its model, versions and
  battery.
- Warns you when a tracker has stayed with you over a real distance.

## Good to know

- The distance is only an estimate.
- A tracker that changes its address every few minutes is not caught.
- It does not pair or write, and does not see classic Bluetooth.
- Connecting is something the other device can notice.

## What it needs

Maker names are downloaded in **Settings ›
Manufacturers**, to the microSD.

## How it works

Status: [Phase 5](../ROADMAP.md#phase-5--co-processor-remote-id-wi-fi-and-bluetooth).
How the co-processor listens, how devices are identified and what the tracker
watch can catch are in [Scanners](../SCANNERS.md).

- The listing comes from advertisements alone. A detail shows the decoded
  payload, the advertised services (with a warning that the list is not
  complete) and what the address type means.
- The maker comes from the Bluetooth SIG company id or, for a public address,
  from the IEEE block.
- What a connection reads (Device Information and battery) is cached, so a
  device is never read twice. One device at a time.
- `svc_trackers` is the watch for unwanted trackers, and works with the app
  closed.
- Remote ID transmitters are not listed here: [Air traffic](TRAFFIC.md) has them.
