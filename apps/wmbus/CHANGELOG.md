# Changelog

## [1.0.0](https://github.com/avelad/aether/compare/app-wmbus-v0.1.0...app-wmbus-v1.0.0) (2027-01-02)


### ⚠ BREAKING CHANGES

* **os_ui:** the app API is 2.0. os_audio_set_volume is removed, and card apps built for API 1.x do not open on this system.

### Features

* **os_ui:** build every screen from shared buttons, switches and words ([#139](https://github.com/avelad/aether/issues/139)) ([b7cf5f6](https://github.com/avelad/aether/commit/b7cf5f6a3e7302c73d093199184dcfac7ac43a5a))
* **os_ui:** build every screen from the same shared components ([#128](https://github.com/avelad/aether/issues/128)) ([34ee2fa](https://github.com/avelad/aether/commit/34ee2fa3b9287b1f3da2c3ff19c277269253a3b8))
* **os_ui:** share fields, rows, dropdowns, sliders and notices ([#142](https://github.com/avelad/aether/issues/142)) ([f3c47a6](https://github.com/avelad/aether/commit/f3c47a6c1eb5c9467320d6aa49a352df920ab7c1))

## 0.1.0 (2026-12-22)


### Features

* **wmbus:** add the wireless M-Bus meter reader external app ([#44](https://github.com/avelad/aether/issues/44)) ([35efc97](https://github.com/avelad/aether/commit/35efc978c2ef52d48e70eb31cd56af0e9ad45f49))
* **wmbus:** filter and sort the meters, and list up to 200 ([#53](https://github.com/avelad/aether/issues/53)) ([7eb9384](https://github.com/avelad/aether/commit/7eb93847013469c0eb8263c515a36dafadfea7e4))
* **wmbus:** read Apator, Diehl, Qundis, BMETERS and other makers' own layouts ([#50](https://github.com/avelad/aether/issues/50)) ([ab6eab2](https://github.com/avelad/aether/commit/ab6eab28542cc274ca04ddc9456d4d42a4072556))
* **wmbus:** read compact frames, with the formats full frames teach ([#52](https://github.com/avelad/aether/issues/52)) ([06cbdcf](https://github.com/avelad/aether/commit/06cbdcfde4d98d5786afa9816409c2e050dd8ce0))
* **wmbus:** read Techem's heat cost allocators, water meters and smoke detectors ([#48](https://github.com/avelad/aether/issues/48)) ([62d0735](https://github.com/avelad/aether/commit/62d0735cdfa93f17eff647c32b4c6855a937c98c))
* **wmbus:** read the OMS meters of wmbusmeters' drivers, with their flags ([#51](https://github.com/avelad/aether/issues/51)) ([df0e0f3](https://github.com/avelad/aether/commit/df0e0f3310fe5bf5d956886dcfc5e5c672676dfb))
