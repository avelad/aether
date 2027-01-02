# Changelog

## [2.0.0](https://github.com/avelad/aether/compare/aether-v1.8.1...aether-v2.0.0) (2027-01-02)


### ⚠ BREAKING CHANGES

* **os_ui:** the app API is 2.0. os_audio_set_volume is removed, and card apps built for API 1.x do not open on this system.

### Features

* **appload:** HTTP requests and WebSockets for card apps ([#137](https://github.com/avelad/aether/issues/137)) ([7e97229](https://github.com/avelad/aether/commit/7e972296843a275500a5c14073f3b1538d9e29fa))
* **appload:** servers, network tools and MQTT for card apps ([#138](https://github.com/avelad/aether/issues/138)) ([f923149](https://github.com/avelad/aether/commit/f9231492bbce12fb9a68a4605bd9d25ac0db3adc))
* **appload:** sockets, TLS and ping for card apps ([#135](https://github.com/avelad/aether/issues/135)) ([a9c2a33](https://github.com/avelad/aether/commit/a9c2a33b88c326ad99ac84a62256efad56cb19f7))
* **ble:** follow a device's value live ([#171](https://github.com/avelad/aether/issues/171)) ([384b20e](https://github.com/avelad/aether/commit/384b20e3a7078df6ec452d4b20813877aa624b07))
* **board:** keep the time in the AIR's own clock chip ([#141](https://github.com/avelad/aether/issues/141)) ([60f0ea1](https://github.com/avelad/aether/commit/60f0ea135492f4b6469998537daf372a0afcea30))
* **board:** say when a microSD is exFAT ([#161](https://github.com/avelad/aether/issues/161)) ([f200496](https://github.com/avelad/aether/commit/f20049696b31d745ab0fac18debe45e78f6f1cf5))
* **cells:** find NB-IoT cells, and choose what to search ([#134](https://github.com/avelad/aether/issues/134)) ([f545250](https://github.com/avelad/aether/commit/f5452507655591fa9ac33070abd1297610b62213))
* **coproc:** receive with the ESP32-C5 on V2 and the AIR ([#164](https://github.com/avelad/aether/issues/164)) ([da72036](https://github.com/avelad/aether/commit/da72036b6f4de8e5770d701382dc197b7d145a82))
* **designer:** make simple card apps in the browser ([#167](https://github.com/avelad/aether/issues/167)) ([ff4be15](https://github.com/avelad/aether/commit/ff4be15c45099714bb7e40296f58ed8893ffddf2))
* **os_ui:** build every screen from shared buttons, switches and words ([#139](https://github.com/avelad/aether/issues/139)) ([b7cf5f6](https://github.com/avelad/aether/commit/b7cf5f6a3e7302c73d093199184dcfac7ac43a5a))
* **os_ui:** build every screen from the same shared components ([#128](https://github.com/avelad/aether/issues/128)) ([34ee2fa](https://github.com/avelad/aether/commit/34ee2fa3b9287b1f3da2c3ff19c277269253a3b8))
* **os_ui:** share fields, rows, dropdowns, sliders and notices ([#142](https://github.com/avelad/aether/issues/142)) ([f3c47a6](https://github.com/avelad/aether/commit/f3c47a6c1eb5c9467320d6aa49a352df920ab7c1))
* **radio:** FM, zoom and faster sweeps on the SX1262 ([#168](https://github.com/avelad/aether/issues/168)) ([7eb081e](https://github.com/avelad/aether/commit/7eb081efb0d509be8153f782ff2a7840cbdd62a5))
* **settings:** format an exFAT microSD as FAT32 ([#162](https://github.com/avelad/aether/issues/162)) ([cc970f6](https://github.com/avelad/aether/commit/cc970f6f3342844efae49ff7275123c39c571fa5))
* **subghz:** receive FSK on the LR2021 ([#145](https://github.com/avelad/aether/issues/145)) ([faae8ee](https://github.com/avelad/aether/commit/faae8ee54376891a8d2fa48ed74687a35be4c942))
* **walkie:** add the 83 DCS codes ([#166](https://github.com/avelad/aether/issues/166)) ([3da2de9](https://github.com/avelad/aether/commit/3da2de915d9887f5460f729a9daa9a83d4b94945)), refs [#158](https://github.com/avelad/aether/issues/158)


### Bug fixes

* **calendar:** remind on time a day ahead, and two at once ([#169](https://github.com/avelad/aether/issues/169)) ([1f7b9fb](https://github.com/avelad/aether/commit/1f7b9fbd277f84e1d65472636ea6db7a475aece8))
* **notes:** never lose text, and replace card files safely ([#143](https://github.com/avelad/aether/issues/143)) ([5b1f4b1](https://github.com/avelad/aether/commit/5b1f4b194ffdb1ed366f0f286c9e77e3463fd6fb))

## [1.8.1](https://github.com/avelad/aether/compare/aether-v1.8.0...aether-v1.8.1) (2026-12-27)


### Bug fixes

* **camera:** free the preview buffers for good when the app closes ([#125](https://github.com/avelad/aether/issues/125)) ([e2d7b3f](https://github.com/avelad/aether/commit/e2d7b3fc4e080334d5a3836d596430610ee78171))
* **codes:** bound a QR scan and stop it when its caller is gone ([#127](https://github.com/avelad/aether/issues/127)) ([fefc28d](https://github.com/avelad/aether/commit/fefc28d7a41572a1de4c4531415d47d184a23a25))

## [1.8.0](https://github.com/avelad/aether/compare/aether-v1.7.0...aether-v1.8.0) (2026-12-26)


### Features

* **cells:** receive 2G cells on the LR2021 ([#115](https://github.com/avelad/aether/issues/115)) ([3344c87](https://github.com/avelad/aether/commit/3344c8703e335cf926a300faff719c253a3d8ac1))
* **dect:** add the DECT Scanner external app ([#113](https://github.com/avelad/aether/issues/113)) ([c232549](https://github.com/avelad/aether/commit/c23254907c51294071300ffc51faf1841abcff8c))
* **drones:** warn of a possible drone by its video link ([#101](https://github.com/avelad/aether/issues/101)) ([c75941f](https://github.com/avelad/aether/commit/c75941f5152ee44307f827be629bf41af1add3c4))
* **espectro:** receive from 85 MHz on the LR2021 ([#108](https://github.com/avelad/aether/issues/108)) ([8450f4f](https://github.com/avelad/aether/commit/8450f4fa60ebae0d0bfca409e0f62517602561e8))
* **fm:** add the FM radio external app ([#111](https://github.com/avelad/aether/issues/111)) ([0edc23f](https://github.com/avelad/aether/commit/0edc23f35e3a4740cfeb1f68b2d1610bcdae7d88))
* **sdk:** card apps can download a small text file ([#106](https://github.com/avelad/aether/issues/106)) ([1241527](https://github.com/avelad/aether/commit/124152749fafbfb0b7038d1f92be6e6e62fe2f97))
* **sky:** add satellite passes ([#107](https://github.com/avelad/aether/issues/107)) ([d24bb1e](https://github.com/avelad/aether/commit/d24bb1e193ab7e362e3e0ed3f15bb6a8cfbb087a))
* **sky:** add the sky external app ([#104](https://github.com/avelad/aether/issues/104)) ([ff2016a](https://github.com/avelad/aether/commit/ff2016a02c9e21d1e3387b45a4f27368618b65a9))
* **walkie:** talk and listen on V1's SX1262 ([#109](https://github.com/avelad/aether/issues/109)) ([fa013a9](https://github.com/avelad/aether/commit/fa013a9b7c0d623343c5cd7e0c3c1eed1d79e180))

## [1.7.0](https://github.com/avelad/aether/compare/aether-v1.6.0...aether-v1.7.0) (2026-12-23)


### Features

* **aprs:** add the APRS receiver external app ([#90](https://github.com/avelad/aether/issues/90)) ([2640015](https://github.com/avelad/aether/commit/2640015bf0dfe7c164033ad2f08535ba0860cab4))
* **cheatsheets:** pin the column headings while a table scrolls ([#89](https://github.com/avelad/aether/issues/89)) ([83cafdb](https://github.com/avelad/aether/commit/83cafdb8cd7d1b57706f609123cc5b18e84facce))
* **drones:** add the DJI drone detector app, and API 1.6 ([#86](https://github.com/avelad/aether/issues/86)) ([36fa05f](https://github.com/avelad/aether/commit/36fa05f583e1c5c3d2196e6a8d9c97e8aa7d4a43))
* **lorawan:** add the LoRaWAN monitor external app ([#84](https://github.com/avelad/aether/issues/84)) ([efc2c8d](https://github.com/avelad/aether/commit/efc2c8d0025ecaaeb7bd1243b0215890e0c8cca8))


### Bug fixes

* **launcher:** cap Home at 4x7 upright and page the rest ([#85](https://github.com/avelad/aether/issues/85)) ([b9b2e0d](https://github.com/avelad/aether/commit/b9b2e0d63d0f250fb8e956bf0f8a7fd3b902659c))
* **radio:** keep SPI transfers alive when DMA memory runs out ([#93](https://github.com/avelad/aether/issues/93)) ([1e2bce2](https://github.com/avelad/aether/commit/1e2bce29440790649a43dbbdca585b681cfecccf))

## [1.6.0](https://github.com/avelad/aether/compare/aether-v1.5.0...aether-v1.6.0) (2026-12-23)


### Features

* **sdk:** API 1.5 with LoRa receive, position and points on Maps ([#81](https://github.com/avelad/aether/issues/81)) ([63068b3](https://github.com/avelad/aether/commit/63068b3d2f554649960a1ab2106a8cceed4fbda7))


### Bug fixes

* **files:** let copy, move, rename and delete reach the card ([#83](https://github.com/avelad/aether/issues/83)) ([9839197](https://github.com/avelad/aether/commit/9839197662beda0425ea955affd8bdff932df2f6))

## [1.5.0](https://github.com/avelad/aether/compare/aether-v1.4.0...aether-v1.5.0) (2026-12-23)


### Features

* **cells:** add the cell scanner external app ([#66](https://github.com/avelad/aether/issues/66)) ([50e75d4](https://github.com/avelad/aether/commit/50e75d4ae0f6e2ab2c19ebabd6121ec1704c3065))
* **cells:** show a search's progress in the middle until the first cell ([#78](https://github.com/avelad/aether/issues/78)) ([163e5a1](https://github.com/avelad/aether/commit/163e5a145cee3d9bba54b484139f67ae0cabdc68))
* **settings:** choose whether USB access to the microSD asks first ([#61](https://github.com/avelad/aether/issues/61)) ([1583c66](https://github.com/avelad/aether/commit/1583c66ac7ab74b0860487b2636e4d04d26009e1))
* **update:** install Aether from the web page with progress on the screen ([#63](https://github.com/avelad/aether/issues/63)) ([0f28c32](https://github.com/avelad/aether/commit/0f28c32ca17bf1dadff588465d80af731ff2290e))


### Bug fixes

* **board:** keep DW-GDMA clocked while the panel shuts down ([#64](https://github.com/avelad/aether/issues/64)) ([a0954b0](https://github.com/avelad/aether/commit/a0954b097d2d8f51ed161688f47e8b3d9c5aa12e))
* **board:** let the cache sync finish before restarting ([#65](https://github.com/avelad/aether/issues/65)) ([836b802](https://github.com/avelad/aether/commit/836b802fad349f1f2991da10ba73d942df16e24b))
* **board:** notice a pulled microSD and take it out safely ([#69](https://github.com/avelad/aether/issues/69)) ([e8ea408](https://github.com/avelad/aether/commit/e8ea408af0da9b94cc2e7f27d1e21765afd1f604))
* **board:** shut down safely while tasks use the card and the screen ([#67](https://github.com/avelad/aether/issues/67)) ([c91de68](https://github.com/avelad/aether/commit/c91de689d92633afb63e8333bb6b7613771ac5ae))
* **cells:** find cells with every radio off and a crystal far off ([#76](https://github.com/avelad/aether/issues/76)) ([27f4d8b](https://github.com/avelad/aether/commit/27f4d8b2340600dc35bb991464cb354a77ea9c0c))
* **notify:** close the banner when its notification is dropped ([#77](https://github.com/avelad/aether/issues/77)) ([ce909a0](https://github.com/avelad/aether/commit/ce909a0b00a5151f7854e0df619b892ce44b3537))
* **settings:** be visible over Bluetooth only while it is on ([#62](https://github.com/avelad/aether/issues/62)) ([bd9cdc0](https://github.com/avelad/aether/commit/bd9cdc0d1afbe44c116640ea0db124c70b13563b))
* **settings:** show the internal storage size in kB ([#59](https://github.com/avelad/aether/issues/59)) ([fdd5ebb](https://github.com/avelad/aether/commit/fdd5ebbeb47790b5919b1ed45da4f8010f63ca59))
* **update:** keep the latest release one that devices can update from ([#71](https://github.com/avelad/aether/issues/71)) ([6932753](https://github.com/avelad/aether/commit/6932753a926fafa0bfe614b74233dade79b4f83d))

## [1.4.0](https://github.com/avelad/aether/compare/aether-v1.3.0...aether-v1.4.0) (2026-12-22)


### Features

* **os_rf:** a session per radio, wM-Bus frames from the SX1262 and CC1101 ([#43](https://github.com/avelad/aether/issues/43)) ([87fe402](https://github.com/avelad/aether/commit/87fe402992effabef78cf842532711610cbdd0ec))
* **os_rf:** level runs from every sub-GHz radio for apps ([#49](https://github.com/avelad/aether/issues/49)) ([6de089a](https://github.com/avelad/aether/commit/6de089a9fd977079e8db2f9277bf9529d6f4e96b))
* **os_rf:** raw I/Q bursts from the co-processor for apps (API 1.3) ([#46](https://github.com/avelad/aether/issues/46)) ([d6ea627](https://github.com/avelad/aether/commit/d6ea62706fd7c31d6d3e94047eb77f8b31f1e70c))
* **os_rf:** receive packets and wM-Bus frames from apps (API 1.2) ([#42](https://github.com/avelad/aether/issues/42)) ([e2ffca8](https://github.com/avelad/aether/commit/e2ffca8cc8786e5483c184eb7f27f7af255e137a))
* **sdk:** text input for card apps ([#54](https://github.com/avelad/aether/issues/54)) ([77f3b04](https://github.com/avelad/aether/commit/77f3b0461a156546bafa3dd6ea05a8ed65ff0cb3))
* **sensors:** add the weather station and TPMS reader external app ([#55](https://github.com/avelad/aether/issues/55)) ([26f2b2a](https://github.com/avelad/aether/commit/26f2b2a557ad50098629f01316283e3172ee2108))
* **store:** uninstall development directories, with every file in them ([#39](https://github.com/avelad/aether/issues/39)) ([05dd918](https://github.com/avelad/aether/commit/05dd918b11b971d93bbcda8d247e44009adce5b4))
* **wmbus:** add the wireless M-Bus meter reader external app ([#44](https://github.com/avelad/aether/issues/44)) ([35efc97](https://github.com/avelad/aether/commit/35efc978c2ef52d48e70eb31cd56af0e9ad45f49))
* **wmbus:** filter and sort the meters, and list up to 200 ([#53](https://github.com/avelad/aether/issues/53)) ([7eb9384](https://github.com/avelad/aether/commit/7eb93847013469c0eb8263c515a36dafadfea7e4))
* **wmbus:** read Apator, Diehl, Qundis, BMETERS and other makers' own layouts ([#50](https://github.com/avelad/aether/issues/50)) ([ab6eab2](https://github.com/avelad/aether/commit/ab6eab28542cc274ca04ddc9456d4d42a4072556))
* **wmbus:** read compact frames, with the formats full frames teach ([#52](https://github.com/avelad/aether/issues/52)) ([06cbdcf](https://github.com/avelad/aether/commit/06cbdcfde4d98d5786afa9816409c2e050dd8ce0))
* **wmbus:** read Techem's heat cost allocators, water meters and smoke detectors ([#48](https://github.com/avelad/aether/issues/48)) ([62d0735](https://github.com/avelad/aether/commit/62d0735cdfa93f17eff647c32b4c6855a937c98c))
* **wmbus:** read the OMS meters of wmbusmeters' drivers, with their flags ([#51](https://github.com/avelad/aether/issues/51)) ([df0e0f3](https://github.com/avelad/aether/commit/df0e0f3310fe5bf5d956886dcfc5e5c672676dfb))


### Bug fixes

* **board:** cap the LR2021 I/Q FSK deviation, hold each burst's last tone ([#41](https://github.com/avelad/aether/issues/41)) ([e3389b1](https://github.com/avelad/aether/commit/e3389b1ae497e0b67a05b9453480d41eb3e41993))

## [1.3.0](https://github.com/avelad/aether/compare/aether-v1.2.1...aether-v1.3.0) (2026-12-16)


### Features

* **cheatsheets:** add the cheat sheets external app ([#34](https://github.com/avelad/aether/issues/34)) ([e6ae587](https://github.com/avelad/aether/commit/e6ae58736038f21e0e8f8c22f76c7392e0abff82))

## [1.2.1](https://github.com/avelad/aether/compare/aether-v1.2.0...aether-v1.2.1) (2026-12-16)


### Bug fixes

* **updates:** reach the update server over Wi-Fi ([#32](https://github.com/avelad/aether/issues/32)) ([0cd9747](https://github.com/avelad/aether/commit/0cd974775e8d25a170bc2341a5fd09e83364ab50))

## [1.2.0](https://github.com/avelad/aether/compare/aether-v1.1.0...aether-v1.2.0) (2026-12-16)


### Features

* **espectro:** sweep 1850-2700 MHz on the co-processor's own receiver ([#29](https://github.com/avelad/aether/issues/29)) ([1908c0e](https://github.com/avelad/aether/commit/1908c0e395bad53c5407f172f843557d2bc9361c))
* **espectro:** sweep on V1's SX1262 ([#23](https://github.com/avelad/aether/issues/23)) ([556857a](https://github.com/avelad/aether/commit/556857a20ecdb96e258fea6605bfd57566ed48b7))
* **subghz:** receive and send on V1's SX1262 ([#24](https://github.com/avelad/aether/issues/24)) ([b580d6c](https://github.com/avelad/aether/commit/b580d6c66e0d4da7bfe772a4e513f6b978b7c973))
* **traffic:** ADS-B on V1's SX1262 ([#21](https://github.com/avelad/aether/issues/21)) ([4711ea1](https://github.com/avelad/aether/commit/4711ea166611831bd444941f397bc49078f2475a))


### Performance

* **board:** free internal DMA memory taken by idle task stacks ([#26](https://github.com/avelad/aether/issues/26)) ([9dd6289](https://github.com/avelad/aether/commit/9dd6289a316efbaa37ac55c24be30ae1138377de))
* **traffic:** keep the SX1262 ADS-B radio task's stack in PSRAM ([#25](https://github.com/avelad/aether/issues/25)) ([20ad614](https://github.com/avelad/aether/commit/20ad6148e9a5e89c82f7b3b17920eeb737a11ad8))

## [1.1.0](https://github.com/avelad/aether/compare/aether-v1.0.0...aether-v1.1.0) (2026-12-14)


### Features

* **apps:** app data on the microSD and 2048, the SDK's example game ([#19](https://github.com/avelad/aether/issues/19)) ([9022521](https://github.com/avelad/aether/commit/902252180c07b635cd74f09832d4bd01aa8cd9df))
* **apps:** external apps on the microSD, with a web store and file manager ([#15](https://github.com/avelad/aether/issues/15)) ([dab2b42](https://github.com/avelad/aether/commit/dab2b428118cad243402d5ba95098f00a913669e))
* **web:** archive tab for remotes, NFC cards and key dictionaries ([#18](https://github.com/avelad/aether/issues/18)) ([2763f8f](https://github.com/avelad/aether/commit/2763f8f979ad7edfbc5da3b8e2c474bd7a16b5b5))


### Bug fixes

* size or bound every snprintf gcc says may truncate ([01cf49e](https://github.com/avelad/aether/commit/01cf49eac045c75d279f1af34097280b1b03a43b))

## [1.0.0](https://github.com/avelad/aether/compare/aether-v1.0.0...aether-v1.0.0) (2026-12-10)


### Features

* **board:** capture the V1 microphone at 30 dB ADC scale-up ([3f51815](https://github.com/avelad/aether/commit/3f5181516bca69b16217a8397e2820a909a29a06))
* **board:** drive the ES8389 (V2) and ES8390 (AIR) audio codecs ([db94e13](https://github.com/avelad/aether/commit/db94e13dfd743c66964cf2e80706aa6dc969213d))
* **board:** receive walkie fm and judge ads-b packets on the lr2021's cpu ([eed6418](https://github.com/avelad/aether/commit/eed6418aea61afa59e0a8c1a0198e2a215dff723))
* **coproc:** join WPA3-Personal networks with SAE ([7be14c6](https://github.com/avelad/aether/commit/7be14c61a76f01669bc90507ceea63089e764dbe))
* **coproc:** roam within a network with 802.11k/v, MBO and 802.11r ([523cd37](https://github.com/avelad/aether/commit/523cd3764c10d788fdcce0cdff709f72598d4c69))
* **espectro:** add 2.4 GHz occupancy and the Wi-Fi layer on the LR2021 ([b353d3c](https://github.com/avelad/aether/commit/b353d3c5155af5b49b9d18e51ecfea73021e5d7a))
* **espectro:** add a zoom view on the LR2021's own FFT ([1810869](https://github.com/avelad/aether/commit/1810869ca8599318aa79ba314c51c88f22b945ed))
* **espectro:** put the bar's controls on one row in both orientations ([13e5503](https://github.com/avelad/aether/commit/13e5503014c8c3e0bb2792e68fa7abc8429d8fea))
* **espectro:** step the occupancy scale's top with the busiest channel ([cc9b9b6](https://github.com/avelad/aether/commit/cc9b9b61e33951635823376f24b6fc15a03a598f))
* **espectro:** sweep the LR2021 from 100 MHz to 2.74 GHz. ([50937b6](https://github.com/avelad/aether/commit/50937b656801c6cfd54a1e29fd3da4fa476df94e))
* **flasher:** publish the web flasher with the newest release on pages ([3e4f0af](https://github.com/avelad/aether/commit/3e4f0af834c137b3a7d33ab1d14708e81949ae0b))
* **maps:** continuous pinch zoom composed on the PPA ([44bd3f7](https://github.com/avelad/aether/commit/44bd3f74911c961106bd542ae9d7204fb8e350ea))
* **maps:** one air traffic layer with the lr2021's 868 mhz aircraft ([f8da233](https://github.com/avelad/aether/commit/f8da2332d4c1cb2c020e9b722283dd45c899b7e6))
* **maps:** preview and adjust waypoint locations ([cb1dd8a](https://github.com/avelad/aether/commit/cb1dd8ad834c5538652983abbb1eaec964765302))
* **maps:** replace zoom badge with distance rulers ([e10d18b](https://github.com/avelad/aether/commit/e10d18be25e1bc5c00f68464bde1679e20bf4fec))
* **maps:** show aircraft silhouettes by reported type ([9371eed](https://github.com/avelad/aether/commit/9371eedf99a351db18e15faefc80e76c925972f7))
* **mesh:** add CAD access and adaptive metadata traffic ([69f9ffa](https://github.com/avelad/aether/commit/69f9ffa28dbb1ee342975841b8dd7da7976fb9e2))
* **mesh:** add configurable opt-in device telemetry ([46267ec](https://github.com/avelad/aether/commit/46267ecd12b7924d2c541535909b7dc3611fd8b8))
* **mesh:** add confirmed routes and node data queries ([094f020](https://github.com/avelad/aether/commit/094f020555727b3282cc6d2298bacfe40bcaf43c))
* **mesh:** add meshtastic 2.8 identity and authenticated packets ([75056a2](https://github.com/avelad/aether/commit/75056a2d38d5525c094678d9f0508a3e9718f6d3))
* **mesh:** add opt-in mesh beacon broadcasts ([7ab0fc6](https://github.com/avelad/aether/commit/7ab0fc6bf314e0067e820bd9d79d2d0cf187d05e))
* **mesh:** add passive preset discovery ([0b204b0](https://github.com/avelad/aether/commit/0b204b07a4764ba30e1cd4373b6634121fb5e1d6))
* **mesh:** add per-channel position and fallback time ([ece1563](https://github.com/avelad/aether/commit/ece15639e1bd0a9b0061de93159be69b743e5bcf))
* **mesh:** add waypoint geofences and local monitoring ([8ee060f](https://github.com/avelad/aether/commit/8ee060f174bff1b2076df96754ee8e3f06dc95a9))
* **mesh:** keep each radio profile's channels and history ([db2e545](https://github.com/avelad/aether/commit/db2e545be524b02797e27ffb0a0c204263ad4164))
* **mesh:** persist routing hints and adaptive hop history safely ([90064c9](https://github.com/avelad/aether/commit/90064c9a916d3f4175689239b7286d46782b6700))
* **mesh:** show the LR2021's per-packet AGC step in node detail ([0a4fcbc](https://github.com/avelad/aether/commit/0a4fcbcfe8e2f6ad25abf4ed7fac0219effd4de2))
* **net:** join WPA2/WPA3-Enterprise networks with PEAP/TTLS ([ff8ec05](https://github.com/avelad/aether/commit/ff8ec059df0b1c96c4980ea8fa8496e962464f1e))
* **nfc:** add official Ultralight C key dictionary ([ade4212](https://github.com/avelad/aether/commit/ade4212b727370a2e9972e7c6bcde36c3223a505))
* **nfc:** add selective reading for hybrid cards ([5310e89](https://github.com/avelad/aether/commit/5310e89da5484221facfc0fbcb6ccd075e4ed27e))
* **nfc:** commit desfire backup writes and emulate ev2 reads ([d18ccc4](https://github.com/avelad/aether/commit/d18ccc433b610680bd7a38931ede0b7ee1a34155))
* **nfc:** decode media records and supported card profiles ([300fc48](https://github.com/avelad/aether/commit/300fc48aa6c4e927a00f9979e7f1621eb7964e46))
* **nfc:** decode NDEF and public Calypso records ([aff2cb9](https://github.com/avelad/aether/commit/aff2cb9953aff16a37825481dac806c78bb89386))
* **nfc:** display passport holder fields and portrait ([668327f](https://github.com/avelad/aether/commit/668327f5114f2ca5e22f17df474c694d88947088))
* **nfc:** emulate type 4a ndef and read passport lds with bac ([54f7f4c](https://github.com/avelad/aether/commit/54f7f4cf816a881f59a413ff9aaa2bd956fec31b))
* **nfc:** expand transport card profiles ([db8acd5](https://github.com/avelad/aether/commit/db8acd5bac5c9ff49e8c81f0ee48a86edc31ad71))
* **nfc:** extend authenticated desfire emulation ([c2ce9d3](https://github.com/avelad/aether/commit/c2ce9d3e1807eaf3b4795871afbf74e8bcc74411))
* **nfc:** identify magic cards and extend cloning and Ultralight ([657f586](https://github.com/avelad/aether/commit/657f5867d148d7f8e9a1c57fd61a9c21c444be7e))
* **nfc:** interpret Clipper and Podorozhnik cards ([7065cc7](https://github.com/avelad/aether/commit/7065cc7849a7061cfc85e59bd572a7a972b96f0f))
* **nfc:** interpret Spanish transit card profiles ([004b8c3](https://github.com/avelad/aether/commit/004b8c3d5030ba9e4e4b88fd73bdec20c41e287e))
* **nfc:** interpret Zaragoza and three more transit profiles ([16d4827](https://github.com/avelad/aether/commit/16d4827869941ef557492ae211c6fc8ac31571b8))
* **nfc:** manage Classic and Ultralight C dictionaries ([1cbdb4d](https://github.com/avelad/aether/commit/1cbdb4d711d621d585d5506e7449a332bad5bf55))
* **nfc:** read passport indexes with pace and decode handover records ([253e730](https://github.com/avelad/aether/commit/253e730fcb42104356abcf2232bf57bde43c2e71))
* **nfc:** read protected DESFire and Type-4B content ([bd1e565](https://github.com/avelad/aether/commit/bd1e56531a17b0227804084c3e9e5ce6fbfa45b8))
* **nfc:** read Spanish DNIe and verify eMRTD authenticity ([e2d488b](https://github.com/avelad/aether/commit/e2d488be407a4df55c8999322665454d554a7843))
* **nfc:** read, save and emulate FeliCa Lite-S ([00869c0](https://github.com/avelad/aether/commit/00869c023cc9c180bab15bd732b5bb37a8dc4512))
* **nfc:** redesign card workflows and add custom names ([19be443](https://github.com/avelad/aether/commit/19be443e8d971c60d38a6200ac74442a0845439e))
* **nfc:** restore st25tb and expand iso and ndef reads ([fa3757e](https://github.com/avelad/aether/commit/fa3757e308c02782d5c9c67dd5b020672cd3f02c))
* **nfc:** scroll landscape memory and track Flipper parity ([81a23e9](https://github.com/avelad/aether/commit/81a23e94c3c8916051c188384f66cbe22b84e7b3))
* **nfc:** separate hybrid captures and extend desfire ([fb7429a](https://github.com/avelad/aether/commit/fb7429a8f018b0cf412161731e0ac066fed7ecfc))
* **nfc:** show transport card summaries ([d709440](https://github.com/avelad/aether/commit/d70944068dcbac16ff310a4bdacbad06c7058a3d))
* **nfc:** support Classic Mini/1K/4K and encrypted emulation ([c0c5af3](https://github.com/avelad/aether/commit/c0c5af306b435085cfaecb2ef07d6d0d098bb530))
* **nfc:** support ISO15693 and ICODE SLIX workflows ([c78a230](https://github.com/avelad/aether/commit/c78a230bbf435d03c963e666d0fb92c854ccea3d))
* **nfc:** synchronize saved mifare classic cards ([56d7608](https://github.com/avelad/aether/commit/56d7608759890482eee23f871c154891c5e5e935))
* **nfc:** unlock Ultralight and NTAG with a reader or UID ([efeb9c6](https://github.com/avelad/aether/commit/efeb9c666b7af9ae5727e23b649859f25e600072))
* **nfc:** use Flipper files and add key recovery and public reads ([03ec0f5](https://github.com/avelad/aether/commit/03ec0f5c227d538ebd415c4716b030fe7e3d24ef))
* **os_ctrl:** add quick screen rotation ([c6c25a9](https://github.com/avelad/aether/commit/c6c25a961c5c0c9d3fcd104645a2839536ac8215))
* **os_ctrl:** show who holds each radio chip and give the LR2021 to the open app ([2d7ed10](https://github.com/avelad/aether/commit/2d7ed10ddb7388dc9bf4cbb05d47ce4bdaea62f9))
* **settings:** customize control center contents and order ([20c6611](https://github.com/avelad/aether/commit/20c661114031b8245c3b6066fa92312f254ac428))
* **settings:** redesign the Wi-Fi screen and join hidden networks ([291a03e](https://github.com/avelad/aether/commit/291a03eab4ade1992ecfb0d08362d458710337d4))
* **settings:** unify every detail and nested network page ([1a9fa86](https://github.com/avelad/aether/commit/1a9fa86e00acd382573b302b0b27f9701af6a1e1))
* **settings:** unify home, lock and GNSS details ([eb5b2d6](https://github.com/avelad/aether/commit/eb5b2d69a3f4d4a38140d0cf47dee0f07231e9e9))
* **setup:** add responsive first-boot configuration ([ee66b8e](https://github.com/avelad/aether/commit/ee66b8e70d0b8216af743c966fc5a20cef3ff3bc))
* **subghz:** slice ook and play fsk on the lr2021's own cpu ([84b542e](https://github.com/avelad/aether/commit/84b542e2944c09749d603c07e28430f766c7c55b))
* **traffic:** add stepped radar zoom and accept distant ADS-B ([049062d](https://github.com/avelad/aether/commit/049062d49bedbf59254a64d7a3eed6ba18322e9a))
* **traffic:** show aircraft silhouettes in the list and radar ([5aa2590](https://github.com/avelad/aether/commit/5aa2590217c800953009ae1cea477147497e665c))
* **traffic:** unify remote id, ads-b, flarm, ads-l and fanet in air traffic ([b923042](https://github.com/avelad/aether/commit/b9230426fea19e913327b6f760eefa713065f1a5))
* **updates:** release with release-please and install from the internet ([7352832](https://github.com/avelad/aether/commit/73528329a31869b81441b883c82977795c5953c0))


### Bug fixes

* **board:** enable VBUS ADC so V2 PD contracts can complete ([577e7fd](https://github.com/avelad/aether/commit/577e7fd1f027e5e4d1f667983ed12c3706b64bd6))
* **build:** target pre-production esp32-p4 silicon on v2 ([c41fd1a](https://github.com/avelad/aether/commit/c41fd1a9d225ce3c82ffd8d45b9528090b06f1fe))
* **ci:** resolve symlinks before deciding a warning is in libraries/ ([c6e90a5](https://github.com/avelad/aether/commit/c6e90a53602652c5223ac75ff5d64748e2aea4ed))
* **docs:** list supported languages on hover ([e58b44b](https://github.com/avelad/aether/commit/e58b44bf24deb336b87f56487089e786d39bb981))
* **docs:** show language hints immediately on hover and focus ([ca0a6b6](https://github.com/avelad/aether/commit/ca0a6b67292eeb1479b106b3ad9e8bc7d9641761))
* **espectro:** prevent frequency reference labels from overlapping ([fa196a7](https://github.com/avelad/aether/commit/fa196a7a6cd6f3537b068abaeccef6559a26201d))
* **flash:** grow the OTA slots to 7.75 MiB and repair the CI checks ([d6ed5b6](https://github.com/avelad/aether/commit/d6ed5b62e9d3936e6f639bbb5ace3b36483671f4))
* **maps:** dismiss waypoint help when navigation starts ([65eb4eb](https://github.com/avelad/aether/commit/65eb4eb8590d0d6fcca1f8eaff2ceb97838ed4b0))
* **maps:** keep loaded tiles stable during viewport updates ([016e9d0](https://github.com/avelad/aether/commit/016e9d06f17fbe589032241670f6069266be885c))
* **maps:** simplify the layers popup ([11d9cb7](https://github.com/avelad/aether/commit/11d9cb78d8a27a7cefc4978d66d378741dc63117))
* **mesh:** avoid duplicate active community discovery entries ([6b2d3b4](https://github.com/avelad/aether/commit/6b2d3b432d07e263a2c889a4883581a5f2ebae59))
* **mesh:** center unread badges and jump to the latest message ([9d46465](https://github.com/avelad/aether/commit/9d46465edf1f2a7dbe1b2bc88af8814747e49963))
* **mesh:** centre channel information row contents ([de241bc](https://github.com/avelad/aether/commit/de241bcde038e547bed259a48e189039bc6a970b))
* **mesh:** close priority 2.8 compatibility gaps ([2f49ec5](https://github.com/avelad/aether/commit/2f49ec544b39fc0e4d04dfd8b63f908043cd4097))
* **mesh:** hide unavailable invitation settings ([0e28d53](https://github.com/avelad/aether/commit/0e28d53466dc7461e3c95e7a082c918283c184d7))
* **mesh:** keep the chosen LoRa antenna when Meshtastic restarts ([ba3c914](https://github.com/avelad/aether/commit/ba3c9147bcfc0ab670882d9fd3907d8059682b99))
* **mesh:** keep the screen awake during discovery ([283d514](https://github.com/avelad/aether/commit/283d514bfc8ed83b88632d2e3d187535b3c420a6))
* **mesh:** persist unread progress while scrolling conversations ([d93807c](https://github.com/avelad/aether/commit/d93807ccbc39518111dedbc1b34685f2e46abcd1))
* **mesh:** place portrait node queries after received readings ([0bb5614](https://github.com/avelad/aether/commit/0bb56146cba1caeeb3bfbcc69c7998a5a3848dac))
* **mesh:** post receive notifications after the packet frame returns ([6e341ae](https://github.com/avelad/aether/commit/6e341aea09571092bc8fda3dfab511cda3435a61))
* **mesh:** reserve stack headroom for the mesh worker ([ef99931](https://github.com/avelad/aether/commit/ef99931dac032dac3e3782645d3ae58aa8440c27))
* **meshtastic:** two centred node actions per row in landscape ([36a698a](https://github.com/avelad/aether/commit/36a698acef26b084ddf97d6e2bec09942b6f11bb))
* **nfc:** fit the passport field in landscape ([69de2b6](https://github.com/avelad/aether/commit/69de2b6e3607383b07b5f764ff3758560e573a91))
* **nfc:** keep privacy unlock available after inventory ([d8bb80f](https://github.com/avelad/aether/commit/d8bb80f76db07d1d0ab8c8ca6332555573c4a208))
* **nfc:** load completed classic snapshots before reuse ([a054ac1](https://github.com/avelad/aether/commit/a054ac1cab870483298a0b146d1f02743d4772ee))
* **nfc:** scroll long passport field values ([009aeaa](https://github.com/avelad/aether/commit/009aeaa3620fbefb50615cc8fa0a30ee7c551772))
* **nfc:** share the iso-dep block number across fragments ([ba7218f](https://github.com/avelad/aether/commit/ba7218f88a4e980b966a36c5999508c80c1a275a))
* **nfc:** use the board integer type for portrait fitting ([28c4a41](https://github.com/avelad/aether/commit/28c4a419f2a2afa4371897feeca523ca58bb57a0))
* **nfc:** validate restores and cancel progress timers on exit ([1bfa5b6](https://github.com/avelad/aether/commit/1bfa5b6702595d8bfd0be76a7119faa2cc0983d5))
* **nfc:** verify the nol network application ([4ae002b](https://github.com/avelad/aether/commit/4ae002b6c7e3599fab0075d6160321ffd2e9826b))
* **os_ctrl:** align icons with wrapped captions ([0d06e0f](https://github.com/avelad/aether/commit/0d06e0ff82fb3d5c85f388fcc583e073249237c9))
* **os_ctrl:** close control center when rotating ([6380c02](https://github.com/avelad/aether/commit/6380c02f6384a19398df0554cea0db2658f95653))
* **os_ctrl:** preserve the original control center defaults ([53df0c4](https://github.com/avelad/aether/commit/53df0c48dbff2598cdd85e3125b41911b41f2739))
* **os_ui:** history panel covers the calculator, waypoint pick sized ([a54a840](https://github.com/avelad/aether/commit/a54a8409c8cec98d9a6a30219bb189df5ac18ab2))
* **settings:** align factory reset with the shared UI design ([a045342](https://github.com/avelad/aether/commit/a045342ec5e797c206953b0505debff5db970eaa))
* **settings:** enlarge slider touch targets ([8079c10](https://github.com/avelad/aether/commit/8079c10db940d53ff3fbe7d4ed1142eb0c65e409))
* **settings:** group ads-b with remote id ([5627c9b](https://github.com/avelad/aether/commit/5627c9b4f62a2be168593a1f324862cd69d170ff))
* **settings:** hide antenna app list for sx1262 ([718f290](https://github.com/avelad/aether/commit/718f2900e10510b91b22eff93a577aedc93e1b31))
* **settings:** one layout and clearer words for air traffic and antennas ([5f5226c](https://github.com/avelad/aether/commit/5f5226ce72a242a8adb31b6c84e610ed9ed156c9))
* **settings:** remove manufacturers from storage ([9941115](https://github.com/avelad/aether/commit/99411155143b772a138766a0ac494ec0c682b451))
* **setup:** center the compass preview in both orientations ([b46da72](https://github.com/avelad/aether/commit/b46da72d6cd591cb7f3ba7a28ca9ae56edd96893))
* **sim:** make the gallery sweep deterministic and run it beside the firmware ([c0b92b2](https://github.com/avelad/aether/commit/c0b92b2e52f11d4571013b11284602a54202cf13))
* **sim:** read NVS values back at their full width ([f0018b0](https://github.com/avelad/aether/commit/f0018b0798071fb055a7c200df55cc99821428c5))
* **sim:** use lv_obj_is_scrollable and lv_obj_is_floating in mesh UI tests ([c33fd39](https://github.com/avelad/aether/commit/c33fd39e7168eaabee438f41a6b5037926692517))
* **site:** link files in submodules to their upstream at the pinned commit ([863e87e](https://github.com/avelad/aether/commit/863e87e56c524a8b9754b1a796295b7af1af2642))
* **subghz:** remove low-band note from frequency selector ([126d014](https://github.com/avelad/aether/commit/126d01415deace734b7d71239c6cbaf4918af4c3))
* **tiles:** close idle download connections before keepalive aborts them ([bb92027](https://github.com/avelad/aether/commit/bb920271ad0406e9c4f270b5de89525f313b235e))
* **trackers:** take origin and movement only from a settled GNSS fix ([f2f4fc4](https://github.com/avelad/aether/commit/f2f4fc4fa9cce62083dcf1ef807ed6f4903f5525))
* **traffic:** keep contact rows compact on narrow screens ([5946ab2](https://github.com/avelad/aether/commit/5946ab288d706d2323f59bfa9921467a1e21fb84))
* **traffic:** one air traffic status icon and a balanced listen sheet ([3a2c9b5](https://github.com/avelad/aether/commit/3a2c9b51dc136f42e437d95bf7e041b4553b8689))
* **traffic:** refresh radar GPS activation state ([71bfce0](https://github.com/avelad/aether/commit/71bfce0f7193ff78c6c910670e22231d61dbff1c))
* **ui:** remove redundant Meshtastic pause captions ([303cd20](https://github.com/avelad/aether/commit/303cd20635bb6c36ec5d4fd1f7c0bc549f127cb1))


### Performance

* **espectro:** overlap the zoom's FFTs and retune without a reload ([f46f856](https://github.com/avelad/aether/commit/f46f8561b637f7e032f43203c263f2ad2a943b70))
* **maps:** hand decoded downloads to the map and cut per-frame work ([895a698](https://github.com/avelad/aether/commit/895a698f04304aa5c52b4fc338e5da8a570dae34))
* **maps:** load zoom tiles without blocking the UI ([0d973c1](https://github.com/avelad/aether/commit/0d973c167708c6693da8ab6c0558dbe608790db8))
* **maps:** one draw a frame, row write-back and next-level read-ahead ([a9809ec](https://github.com/avelad/aether/commit/a9809ec7766a41a55f48ebcf6ea0658dd8bb56f7))
