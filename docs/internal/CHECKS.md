# Checks still to do on hardware

What is built, passes its tests on a computer, and has not been seen working on a
board. A line leaves when it is checked: what the check gave goes to
[MEASUREMENTS](MEASUREMENTS.md), and [SUPPORT](../SUPPORT.md) changes if a user
would notice.

## V1, with what there is

### System

- [ ] **Soak run** of many hours with Remote ID, Meshtastic and the scanners on.
      Three hours are done: memory flat, no restart.
- [ ] **Power**: with Wi-Fi associated, Ethernet with a link, each brightness level,
      GNSS, and from the USB side. The battery side is in MEASUREMENTS.
- [ ] Screen off by stopping the DSI stream on the TFT panel. Done on the AMOLED.
- [ ] Whether the AMOLED's sleep saves more than blanking it.
- [ ] Pull the microSD out by hand and put another one in. Done by cutting its power.
- [ ] Put in an exFAT microSD, at boot and with the system running: Home, Settings and
      the first-time setup say it has to be FAT32, and a FAT32 one mounts afterwards.
- [ ] Format an exFAT microSD of 64 GB or more in Settings › Storage: how long it takes,
      that a computer reads it, and pulling it half way.
- [ ] Control centre: arrange its buttons by touch.
- [ ] Current layouts of Stopwatch, Timer and Alarms by touch.
- [ ] Camera at 180° and 270° with the keyboard fitted.
- [ ] Pinch to zoom in Maps: how it feels and the time a frame takes.
- [ ] Time to a first GPS fix with an antenna known to be good.
- [ ] Update Aether from the internet, against a published release.

### Wi-Fi, Bluetooth and network

- [ ] Join a network that hides its name.
- [ ] Join one with WPA3 only.
- [ ] Join WPA2/WPA3-Enterprise against a real RADIUS server.
- [ ] Roam between two access points of one network.
- [ ] Names found by DNS-SD, NetBIOS and SSDP: how many and how soon.
- [ ] Tracker warning with a tag away from its owner, and its thresholds against the
      board's GPS.
- [ ] Live values of a Bluetooth characteristic: one that notifies (a heart rate
      strap), one that only indicates (a thermometer), losing the connection and
      trying again.
- [ ] File service over Bluetooth from Android.

### Meshtastic

Against a node with stock 2.8.2 firmware:

- [ ] Signed identity, channel AEAD and acknowledgement proofs.
- [ ] Geofences: exchange, and walking across a boundary.
- [ ] Position and telemetry queries, received sensor reports and the chosen fields.
- [ ] Permission and precision of position per channel, and time taken from the mesh.
- [ ] Mesh invitations.
- [ ] Find meshes, with nodes on several presets.

On the air:

- [ ] Several hops: learned relays, hidden nodes and recovery.
- [ ] Hours of congestion: adaptive hops and waiting for a free channel, 2.4 GHz too.
- [ ] Packets lost in bursts and over hours.
- [ ] Transmit power on a wattmeter, and which amplifier the SX1262 uses.

### Radios

- [ ] Sub-GHz: a real FM remote decoded, on the LR2021 and on the SX1262, and one
      sent by the LR2021 and by the SX1262 answered by its receiver.
- [ ] Sub-GHz on the SX1262: a real AM receiver answered with the gaps at low power.
- [ ] Sensors: a real tyre sensor on the SX1262, in FSK.
- [ ] Air traffic: one FLARM, ADS-L or FANET packet, at a gliding or paragliding site.
- [ ] ADS-B on the SX1262, outdoors with a 1090 MHz antenna.
- [ ] Espectro: a sent message seen after the SX1262 is given back; the co-processor
      from 2700 to 2920 MHz against a reference; its refusal with Wi-Fi connected.
- [ ] Walkie Talkie: range, transmit power and harmonics; the released package
      against a hand-held. On the SX1262, a hand-held heard through the signs of I
      and Q, and beside a stronger one two or three channels away.
- [ ] NFC, each with real cards or readers: Classic Mini and 4K, writing and
      restoring, NTAG and Ultralight writing, passwords and the Ultralight C
      dictionary, SLIX, FeliCa, ST25TB, DESFire with keys, Type 4, magic cards,
      weak key recovery, hybrid cards.
- [ ] NFC emulation in front of a reader, each kind.
- [ ] A `.nfc` file taken to a Flipper Zero and back.

### Apps from the Store

- [ ] 2048 on a board.
- [ ] Sensors: a real weather station and a real tyre; FSK tyres on the CC1101.
- [ ] Drone Detector: a flight with the app itself, how soon it warns and how far;
      O2 and O3 drones.
- [ ] FM radio: hours of playing.
- [ ] Sky: the satellites' download and speed, and the position from a real fix.
- [ ] APRS: distances with a satellite fix.
- [ ] LoRaWAN: a device's own transmission.
- [ ] Cell Scanner: networks of other countries.
- [ ] A run of the released packages of DECT Scanner and FM radio.

## V1, with another board or part

- [ ] The V1 with the QMI8658 and QMC6309 sensors: axes and compass.

## V2, when there is one

- [ ] It starts; both panels, touch, card, camera, vibration, sensors' axes.
- [ ] Co-processor C5: link, update, Remote ID, both Wi-Fi bands.
- [ ] Its memory with a station and a long download, Bluetooth on: speed, and the least
      heap left (the buffers are half the C6's, and part of the driver runs from flash).
- [ ] Its capture over SDIO: Espectro in the three widths and at 5 GHz, Drone Detector
      with a real drone.
- [ ] LR2021: Meshtastic, Sub-GHz, Espectro, ADS-B; its interrupt on GPIO 5.
- [ ] Battery (AXP517): full, missing pack, current, temperature protection, end of
      charge, external battery selector; PD fixed and PPS with real chargers.
- [ ] Sound (ES8389): play at 16, 44.1 and 48 kHz, record, volume range, start-up
      noise; volume keys and their panel.
- [ ] USB Ethernet: link, DHCP, falling back to Wi-Fi; power on the USB-A port.
- [ ] Power button short and long, restart and power off; front light.
- [ ] Keyboard accessory and its radios on V2's pins.
- [ ] Update from the card and rollback; time to start.

## AIR, when there is one

- [ ] It starts; both panels, touch, card, camera, vibration, sensors' axes.
- [ ] Co-processor C5, as on V2.
- [ ] LR2021, as on V2; its interrupt on GPIO 2.
- [ ] GNSS of the nRF9151: capture its UART first, then fix and restarts.
- [ ] NFC on board: read, write, emulate, and the handover between the two stacks.
- [ ] Infrared: receive, send, carrier, range and the long frames of air conditioners.
- [ ] Clock (RX8130CE): set, read after a restart and after power off, and how long
      its backup lasts.
- [ ] Battery and charging, as on V2; sound (ES8390) and the speaker's polarity.
- [ ] Power button, volume keys, front light; update and rollback; time to start.

## Not explained yet

- V1 reported *no battery* for a while once, after a full power cycle with USB in.
  Not seen again.
- An EN reset with the battery switch on starts V1 in download mode. GPIO 35, which
  is also Ethernet's TXD1, is the suspect.
- The lines 30 kHz apart around 869.5 MHz in Espectro's zoom keep their frequency
  when it is retuned, so they are not the chip's own; their source is unknown.
- One whole start gave the co-processor's I/Q at half the usual speed. A restart
  cured it.
