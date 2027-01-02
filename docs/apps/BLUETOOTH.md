# Bluetooth

**Included with Aether**

**Needs:** Bluetooth or Remote ID

**Optional:** microSD

The Bluetooth devices around you and what they say about themselves.

![Bluetooth in portrait](../images/apps/ble-portrait.png)
![Bluetooth in landscape](../images/apps/ble-landscape.png)
![A heart rate live](../images/apps/ble-live.png)

## What it does

- Recognises beacons, trackers, Apple, Google, Microsoft, Xiaomi and Tuya
  devices, and names the maker.
- Shows the signal and an estimate of the distance.
- Sorts, and filters by connectable, identified, named or near.
- Connects to a device when you open it, to read its model, versions, battery
  and services.
- **See it live** follows one value of that device as it sends it: heart rate,
  temperature, humidity, pressure, battery, power, speed or cadence, with its
  last minute drawn. A value it does not know is shown as bytes.
- Warns you when a tracker has stayed with you over a real distance.

## Good to know

- The distance is only an estimate.
- A tracker that changes its address every few minutes is not caught.
- While a value is live, the Bluetooth scanner and Remote ID are paused.
- It does not pair or write, and does not see classic Bluetooth.
- Connecting is something the other device can notice.

## What it needs

Maker names are downloaded in **Settings ›
Manufacturers**, to the microSD.

## How it works

How the co-processor listens, how devices are identified and what the tracker
watch can catch are in [Scanners](../SCANNERS.md).

- The listing comes from advertisements alone. A detail shows the decoded
  payload, the advertised services (with a warning that the list is not
  complete) and what the address type means.
- The maker comes from the Bluetooth SIG company id or, for a public address,
  from the IEEE block.
- What a connection reads (Device Information, battery and the list of services)
  lasts while the detail is open. One device at a time.
- A live value connects again, subscribes to that characteristic and hangs up when
  its screen closes. It is offered on each one that notifies or indicates.
- `svc_trackers` is the watch for unwanted trackers, and works with the app
  closed.
- Remote ID transmitters are not listed here: [Air traffic](TRAFFIC.md) has them.
