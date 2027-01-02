# Changelog

## [2.0.0](https://github.com/avelad/aether/compare/coproc-v1.3.0...coproc-v2.0.0) (2027-01-02)


### ⚠ BREAKING CHANGES

* **os_ui:** the app API is 2.0. os_audio_set_volume is removed, and card apps built for API 1.x do not open on this system.

### Features

* **ble:** follow a device's value live ([#171](https://github.com/avelad/aether/issues/171)) ([384b20e](https://github.com/avelad/aether/commit/384b20e3a7078df6ec452d4b20813877aa624b07))
* **coproc:** receive with the ESP32-C5 on V2 and the AIR ([#164](https://github.com/avelad/aether/issues/164)) ([da72036](https://github.com/avelad/aether/commit/da72036b6f4de8e5770d701382dc197b7d145a82))
* **os_ui:** build every screen from the same shared components ([#128](https://github.com/avelad/aether/issues/128)) ([34ee2fa](https://github.com/avelad/aether/commit/34ee2fa3b9287b1f3da2c3ff19c277269253a3b8))

## [1.3.0](https://github.com/avelad/aether/compare/coproc-v1.2.0...coproc-v1.3.0) (2026-12-22)


### Features

* **os_rf:** raw I/Q bursts from the co-processor for apps (API 1.3) ([#46](https://github.com/avelad/aether/issues/46)) ([d6ea627](https://github.com/avelad/aether/commit/d6ea62706fd7c31d6d3e94047eb77f8b31f1e70c))

## [1.2.0](https://github.com/avelad/aether/compare/coproc-v1.1.0...coproc-v1.2.0) (2026-12-16)


### Features

* **espectro:** sweep 1850-2700 MHz on the co-processor's own receiver ([#29](https://github.com/avelad/aether/issues/29)) ([1908c0e](https://github.com/avelad/aether/commit/1908c0e395bad53c5407f172f843557d2bc9361c))

## [1.1.0](https://github.com/avelad/aether/compare/coproc-v1.0.0...coproc-v1.1.0) (2026-12-14)


### Features

* **apps:** external apps on the microSD, with a web store and file manager ([#15](https://github.com/avelad/aether/issues/15)) ([dab2b42](https://github.com/avelad/aether/commit/dab2b428118cad243402d5ba95098f00a913669e))

## [1.0.0](https://github.com/avelad/aether/compare/coproc-v1.0.0...coproc-v1.0.0) (2026-12-10)


### Features

* **coproc:** join WPA3-Personal networks with SAE ([7be14c6](https://github.com/avelad/aether/commit/7be14c61a76f01669bc90507ceea63089e764dbe))
* **coproc:** roam within a network with 802.11k/v, MBO and 802.11r ([523cd37](https://github.com/avelad/aether/commit/523cd3764c10d788fdcce0cdff709f72598d4c69))
* **net:** join WPA2/WPA3-Enterprise networks with PEAP/TTLS ([ff8ec05](https://github.com/avelad/aether/commit/ff8ec059df0b1c96c4980ea8fa8496e962464f1e))
* **updates:** release with release-please and install from the internet ([7352832](https://github.com/avelad/aether/commit/73528329a31869b81441b883c82977795c5953c0))
