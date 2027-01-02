#!/usr/bin/env bash
# Host tests — no ESP-IDF, no board. Run: ./test/host/run.sh
set -e
cd "$(dirname "$0")/../.."
# Every cc this suite runs -- here, in the run_*.sh scripts and from the Python
# runners -- sees the POSIX and BSD declarations the code uses (fileno, fsync,
# strnlen, ...). macOS's libc and the device's newlib show them under -std=c11;
# glibc hides them unless asked. A wrapper first on PATH reaches all three.
REAL_CC="$(command -v cc)"
CC_SHIM="$(mktemp -d)"
trap 'rm -rf "$CC_SHIM"' EXIT
printf '#!/bin/sh\nexec "%s" -D_DEFAULT_SOURCE "$@"\n' "$REAL_CC" > "$CC_SHIM/cc"
chmod +x "$CC_SHIM/cc"
export PATH="$CC_SHIM:$PATH"
bash test/host/run_file_ops.sh
bash test/host/run_image_fit.sh
bash test/host/run_volume_policy.sh
bash test/host/run_air_net.sh
bash test/host/run_sx1262_adsb.sh
cc -std=c11 -Wall -Wextra -Werror -O1 \
   -I components/os_notify/include \
   test/host/test_front_led_policy.c components/os_notify/os_front_led_policy.c \
   -o /tmp/aether_front_led_policy_test
/tmp/aether_front_led_policy_test
# The LR2021's on-chip OOK slicer, against the pulse list its test signal was made from.
cc -std=c11 -Wall -Wextra -Werror -O1 -fsanitize=address,undefined -I components/board/pram \
   test/host/test_lora_ook_slicer.c -lm -o /tmp/aether_lora_ook_slicer_test
/tmp/aether_lora_ook_slicer_test
# The P4's FSK slicer for the LR2021, the same way.
cc -std=c11 -Wall -Wextra -Werror -O1 -fsanitize=address,undefined -I components/board \
   test/host/test_fsk_slicer.c components/board/fsk_slicer.c -lm -o /tmp/aether_fsk_slicer_test
/tmp/aether_fsk_slicer_test
# The LR2021's on-chip ADS-B filter: everything the P4's decoder can accept passes it.
cc -std=c11 -Wall -Wextra -Werror -O1 -fsanitize=address,undefined -I components/adsb/include \
   -I components/board/pram test/host/test_adsb_chip.c components/adsb/adsb.c -lm \
   -o /tmp/aether_adsb_chip_test
# FLARM, ADS-L and FANET: SoftRF's tables and the ADS-L spec's own samples.
cc -std=c11 -Wall -Wextra -Werror -O1 -fsanitize=address,undefined -I components/air868/include \
   test/host/test_air868.c components/air868/air868.c -lm -o /tmp/aether_air868_test
/tmp/aether_air868_test
/tmp/aether_adsb_chip_test
# The radio API: CC1101 registers against SmartRF and the measured sets, the
# LR2021 filters it picked on the boards; os_rf's ring and request checks.
LR20XX_INC=libraries/usp_cpp_bus_driver/third_party/usp/smtc_rac_lib/radio_drivers/lr20xx_driver/inc
cc -std=c11 -Wall -Wextra -Werror -O1 -fsanitize=address,undefined -I components/board -I components/board/include \
   -I "$LR20XX_INC" test/host/test_board_radio_calc.c components/board/board_radio_calc.c \
   -o /tmp/aether_board_radio_calc_test
/tmp/aether_board_radio_calc_test
# exFAT cards: boot sectors and partition tables written by macOS.
cc -std=c11 -Wall -Wextra -Werror -O1 -fsanitize=address,undefined -I components/board -I test/host/fixtures \
   test/host/test_card_fs.c components/board/card_fs.c -o /tmp/aether_card_fs_test
/tmp/aether_card_fs_test
cc -std=c11 -Wall -Wextra -Werror -O1 -fsanitize=address,undefined -I components/os_rf -I components/os_rf/include \
   -I components/board -I components/board/include -I components/os_svc/include -I "$LR20XX_INC" test/host/test_os_rf.c \
   -I components/rid_link/include \
   components/os_rf/os_rf_ring.c components/os_rf/os_rf_check.c components/os_rf/os_rf_cut.c components/os_rf/os_rf_iq.c components/os_rf/os_rf_wmbus.c \
   components/os_rf/os_rf_pulses.c \
   components/board/board_radio_calc.c \
   -o /tmp/aether_os_rf_test
/tmp/aether_os_rf_test
# The .aeapp package: Ed25519 against RFC 8032 (and OpenSSL), both ends.
python3 test/host/test_aeapp.py
# os_appload's manifest.json reader, against hand-written expectations.
cc -std=c11 -Wall -Wextra -Werror -O1 -fsanitize=address,undefined -I components/os_appload -I components/os_appload/include \
   -I components/os_i18n/include -I sdk/include -I test/host/appload_stubs test/host/test_appload_manifest.c \
   components/os_appload/appload_manifest.c -o /tmp/aether_appload_manifest_test
/tmp/aether_appload_manifest_test
# An app's points on Maps: the file's bytes, damaged files, foreign text.
cc -std=c11 -Wall -Wextra -Werror -O1 -fsanitize=address,undefined -I components/os_appload \
   -I components/os_appload/include test/host/test_appload_mapfile.c components/os_appload/appload_mapfile.c \
   -lm -o /tmp/aether_appload_mapfile_test
/tmp/aether_appload_mapfile_test
# A text from the internet: os_fetch_text() against a server played by the
# test, built as for the device; then os_http.h, what an app sees of it.
cc -std=c11 -Wall -Wextra -Werror -O1 -fsanitize=address,undefined -DESP_PLATFORM -I components/os_fetch/include \
   -I test/host/fetch_stubs -I test/host/tiles_stubs test/host/test_os_fetch.c components/os_fetch/os_fetch.c \
   -I components/os_storage/include components/os_storage/os_save.c -o /tmp/aether_os_fetch_test
/tmp/aether_os_fetch_test
for san in address,undefined thread; do
  cc -std=c11 -Wall -Wextra -Werror -O1 -fsanitize=$san -I components/os_appload -I components/os_appload/include \
     -I components/os_fetch/include -I components/os_i18n/include -I sdk/include -I test/host/appload_stubs \
     -I test/host/fetch_stubs -I sim/shims test/host/test_appload_http.c components/os_appload/appload_http.c sim/shims/idf_shim.c \
     -o /tmp/aether_appload_http_test -lm -lpthread
  /tmp/aether_appload_http_test
done
# The sockets, TLS and ping of an app from the card.
./test/host/run_appload_net.sh
# The file service's framing: COBS and CRC-32 reference vectors, the path rule.
cc -std=c11 -Wall -Wextra -Werror -O1 -fsanitize=address,undefined -I components/os_filesvc \
   test/host/test_filesvc_proto.c components/os_filesvc/filesvc_proto.c -o /tmp/aether_filesvc_proto_test
# The store's catalog.txt reader and version order, against hand-written values.
cc -std=c11 -Wall -Wextra -Werror -O1 -fsanitize=address,undefined -I components/store_catalog/include \
   test/host/test_store_catalog.c components/store_catalog/store_catalog.c -o /tmp/aether_store_catalog_test
/tmp/aether_store_catalog_test
/tmp/aether_filesvc_proto_test
python3 test/host/test_coproc_image.py
python3 test/host/run_board_battery.py
# The AIR's clock chip: LILYGO's driver over a register model.
c++ -std=c++17 -Wall -Wextra -Werror -fsanitize=address,undefined -I test/host/rtc_stubs -I sim/shims \
    -I components/board -I components/board/include -I libraries/cpp_bus_driver/src \
    test/host/test_board_rtc_rx8130ce.cpp components/board/board_rtc_rx8130ce.cpp \
    libraries/cpp_bus_driver/src/chip/i2c/rx8130ce.cpp -o /tmp/aether_rtc_rx8130ce_test
/tmp/aether_rtc_rx8130ce_test
python3 test/host/run_nfc_transport.py
cc -std=c11 -Wall -Wextra -Werror -I components/app_nfc -I components/os_storage/include \
    test/host/test_nfc_name.c components/app_nfc/nfc_name.c components/os_storage/os_save.c -o /tmp/aether-nfc-name-test
/tmp/aether-nfc-name-test
cc -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined -I sim/shims -I components/app_nfc -I components/board/include \
    test/host/test_nfc_ndef.c components/app_nfc/nfc_ndef.c -o /tmp/aether-nfc-ndef-test
/tmp/aether-nfc-ndef-test
python3 test/host/run_nfc_data.py
python3 test/host/run_nfc_v.py
python3 test/host/run_nfc_felica.py
python3 test/host/run_nfc_transit.py
python3 test/host/run_nfc_card_profiles.py
python3 test/host/run_nfc_dictionary.py
python3 test/host/run_nfc_magic.py
python3 test/host/run_nfc_magic_session.py
python3 test/host/run_nfc_ultralight.py
python3 test/host/run_nfc_ul_unlock.py
cc -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined -I components/flipper_nfc test/host/test_nfc_antenna.c components/flipper_nfc/flipper_nfc_antenna.c -o /tmp/aether-nfc-antenna-test
/tmp/aether-nfc-antenna-test
python3 test/host/run_nfc_type4.py
python3 test/host/run_nfc_passport_auth.py
python3 test/host/run_j2k.py
python3 test/host/run_nfc_desfire.py
python3 test/host/run_nfc_recovery.py
python3 test/host/run_nfc_recovery_port.py
python3 test/host/run_nfc_signal.py
python3 test/host/run_nfc_listener.py
# Every app carries its own six-language string table and there are 22 of them.
# A string dropped from the MIDDLE of a row shifts every later one in that
# language, and no compiler warns; nor does one warn when "%d devices" becomes
# "%s aparatos", which is undefined behaviour the moment the language changes.

# Reverse DNS: independent wire vectors, compression and malformed replies.
cc -std=c11 -Wall -Wextra -O1 \
   -I components/svc_netscan \
   test/host/test_dns_ptr.c components/svc_netscan/dns_ptr.c \
   -o /tmp/aether_dns_ptr_test
/tmp/aether_dns_ptr_test
python3 test/host/test_lan_bridge.py
cc -std=c11 -Wall -Wextra -Werror -O1 \
   -I components/svc_netscan -I components/svc_netscan/include \
   test/host/test_discovery_wire.c components/svc_netscan/discovery_wire.c \
   components/svc_netscan/net_results.c -o /tmp/aether_discovery_test
/tmp/aether_discovery_test
# Python's localhost responders load exactly the firmware's pure C parsers.
cc -std=c11 -Wall -Wextra -Werror -shared -fPIC \
   components/svc_netscan/discovery_wire.c -o /tmp/aether_discovery_wire.so
AETHER_DISCOVERY_WIRE=/tmp/aether_discovery_wire.so python3 test/host/test_discovery_live.py

# ADS-B: Mode S frames, CPR and the aircraft table, against pyModeS's and
# the 1090 MHz Riddle's vectors and chips the LR2021 received in Madrid.
cc -std=c11 -Wall -Wextra -Werror -O1 \
   -I components/adsb/include \
   test/host/test_adsb.c components/adsb/adsb.c components/adsb/adsb_table.c \
   components/adsb/adsb_country.c components/adsb/adsb_db.c -o /tmp/aether_adsb_test -lm
/tmp/aether_adsb_test

# Map distance rulers: independent ground resolutions and international units.
cc -std=c11 -Wall -Wextra -Werror -O1 -fsanitize=address,undefined \
   -I components/app_maps test/host/test_maps_scale.c components/app_maps/maps_scale.c \
   -o /tmp/aether_maps_scale_test -lm
/tmp/aether_maps_scale_test

# Continuous map zoom: level choice, hysteresis and the PPA's 1/16 scale grid.
cc -std=c11 -Wall -Wextra -Werror -O1 -fsanitize=address,undefined \
   -I components/app_maps test/host/test_maps_zoom.c components/app_maps/maps_zoom.c \
   -o /tmp/aether_maps_zoom_test -lm
/tmp/aether_maps_zoom_test

cc -std=c11 -Wall -Wextra -O1 \
   -I components/svc_gnss/include \
   test/host/test_gnss_parser.c components/svc_gnss/gnss_parser.c \
   -o /tmp/aether_gnss_test -lm
/tmp/aether_gnss_test

# AIR: the NMEA inside the nRF9151's AT stream, against the wire format its
# Serial Modem writes, fed through the parser above.
cc -std=c11 -Wall -Wextra -Werror -O1 \
   -I components/board -I components/svc_gnss/include \
   test/host/test_nrf9151_nmea.c components/board/board_nrf9151_nmea.c \
   components/svc_gnss/gnss_parser.c -o /tmp/aether_nrf9151_nmea_test -lm
/tmp/aether_nrf9151_nmea_test

# User and Position, against byte layouts captured from a real mesh rather than
# round-tripped through our own writer.
cc -std=c11 -Wall -Wextra -O1 \
   -I components/meshtastic/include \
   test/host/test_mesh_payloads.c components/meshtastic/mesh_proto.c \
   -o /tmp/aether_mesh_payloads -lm
/tmp/aether_mesh_payloads

# What a firmware file on the card is -- system, co-processor, or not ours --
# read from the file's own header rather than its name. Also reads dist/ when
# it holds real builds, which pins the hand-made layouts to the toolchain's.
cc -std=c11 -Wall -Wextra -O1 \
   -I components/fw_image/include \
   test/host/test_fw_image.c components/fw_image/fw_image.c \
   -o /tmp/aether_fw_image_test
/tmp/aether_fw_image_test
# The release manifest the Updates app downloads (update.txt). With
# AETHER_RELEASE_DIR set it also checks a publisher's real output.
cc -std=c11 -Wall -Wextra -Werror -O1 \
   -I components/fw_image/include \
   test/host/test_fw_release.c components/fw_image/fw_release.c \
   -o /tmp/aether_fw_release_test
/tmp/aether_fw_release_test

mkdir -p /tmp/aether-calc-i18n
python3 tools/gen-i18n.py components/calc_engine/i18n/E E /tmp/aether-calc-i18n/calc_engine_i18n_E.inc
cc -std=c11 -Wall -Wextra -O1 \
   -I /tmp/aether-calc-i18n -I components/os_i18n/include \
   -I components/calc_engine/include \
   test/host/test_calc_engine.c components/calc_engine/calc_engine.c \
   -o /tmp/aether_calc_test -lm
/tmp/aether_calc_test

cc -std=c11 -Wall -Wextra -O1 \
   -I components/cal_dates/include \
   test/host/test_cal_dates.c components/cal_dates/cal_dates.c \
   -o /tmp/aether_cal_test -lm
/tmp/aether_cal_test

cc -std=c11 -Wall -Wextra -O1 \
   -I components/chrono/include \
   test/host/test_chrono.c components/chrono/chrono.c \
   -o /tmp/aether_chrono_test -lm
/tmp/aether_chrono_test

# What rings in front when the alarm and the timer go off together, and when the
# tone starts again: hand-written step sequences, not round trips.
cc -std=c11 -Wall -Wextra -O1 \
   -I components/os_ring \
   test/host/test_ring_queue.c components/os_ring/ring_queue.c \
   -o /tmp/aether_ring_queue_test
/tmp/aether_ring_queue_test

cc -std=c11 -Wall -Wextra -Werror -O1 -DMESH_MSGS_NO_STORE \
   -I components/meshtastic/include test/host/test_mesh_paging.c \
   components/meshtastic/mesh_paging.c components/meshtastic/mesh_msgs.c \
   -o /tmp/aether_mesh_paging_test
/tmp/aether_mesh_paging_test

# The 2.4 GHz scan's sliding window, against a brute-force recount of the same
# sweeps: a ring that drifts by one is invisible on a graph.
cc -std=c11 -Wall -Wextra -O1 \
   -I components/rfscan_acc/include \
   test/host/test_rfscan_acc.c components/rfscan_acc/rfscan_acc.c \
   -o /tmp/aether_rfscan_test -lm
/tmp/aether_rfscan_test

# The sub-GHz spectrum's window, rows and floor, against a brute-force recount
# of the raw sweeps.
cc -std=c11 -Wall -Wextra -O1 \
   -I components/spec_acc/include \
   test/host/test_spec_acc.c components/spec_acc/spec_acc.c \
   -o /tmp/aether_spec_acc_test -lm
/tmp/aether_spec_acc_test

# Broadcast FM: check words against IEC 62106's matrix, the sound and RDS
# against a station made by an encoder of its own (sim/fm_air.c).
cc -std=c11 -Wall -Wextra -Werror -O1 -fsanitize=address,undefined -I components/os_fm -I sim \
   test/host/test_fm.c components/os_fm/fm_demod.c components/os_fm/fm_rds.c sim/fm_air.c \
   -lm -o /tmp/aether_fm_test
/tmp/aether_fm_test

# The walkie talkie's FM demodulator, CTCSS detector, squelch and FSK modulator,
# against signals synthesised from FM theory and the CTCSS tone list.
cc -std=c11 -D_DEFAULT_SOURCE -Wall -Wextra -O1 \
   -I apps/walkie/src -I components/board/pram \
   test/host/test_walkie_engine.c apps/walkie/src/walkie_engine.c apps/walkie/src/walkie_dcs.c \
   -o /tmp/aether_walkie_test -lm
/tmp/aether_walkie_test

# Its DCS codes, against sdrtrunk's words, through both radios' receivers.
cc -std=c11 -D_DEFAULT_SOURCE -Wall -Wextra -Werror -O2 \
   -I apps/walkie/src -I components/board \
   test/host/test_walkie_dcs.c apps/walkie/src/walkie_engine.c apps/walkie/src/walkie_dcs.c \
   components/board/sx1262_fm_dsp.c \
   -o /tmp/aether_walkie_dcs_test -lm
/tmp/aether_walkie_dcs_test

# The walkie on V1's SX1262: slope detection against the chip's measured filter
# curve, and the sigma-delta stream as synthesizer steps.
cc -std=c11 -D_GNU_SOURCE -Wall -Wextra -O1 \
   -I components/board \
   test/host/test_sx1262_fm.c components/board/sx1262_fm_dsp.c \
   -o /tmp/aether_sx1262_fm_test -lm
/tmp/aether_sx1262_fm_test

# The same radio from the signs of its I and Q, on pins drawn as the chip does.
cc -std=c11 -D_GNU_SOURCE -Wall -Wextra -Werror -O2 \
   -I components/board \
   test/host/test_sx1262_sign.c components/board/sx1262_sign.c \
   -o /tmp/aether_sx1262_sign_test -lm
/tmp/aether_sx1262_sign_test

# Its wide baseband, on the same pins, through the FSK slicer; and the zoom's
# spectrum of it.
cc -std=c11 -D_GNU_SOURCE -Wall -Wextra -Werror -O2 \
   -I components/board \
   test/host/test_sx1262_band.c components/board/sx1262_band.c components/board/fsk_slicer.c \
   -o /tmp/aether_sx1262_band_test -lm
/tmp/aether_sx1262_band_test
cc -std=c11 -D_GNU_SOURCE -Wall -Wextra -Werror -O2 \
   -I components/board \
   test/host/test_zoom_fft.c components/board/zoom_fft.c \
   -o /tmp/aether_zoom_fft_test -lm
/tmp/aether_zoom_fft_test

# 2048's slides, merges, score and save file, against positions worked by
# hand from the game's rules.
cc -std=c11 -Wall -Wextra -Werror -O1 -fsanitize=address,undefined -I apps/2048/src \
   test/host/test_2048.c apps/2048/src/g2048.c -o /tmp/aether_2048_test
/tmp/aether_2048_test

# The cheat sheets' resistor colour code, E24/E96 series, Wi-Fi channel plans
# and PMR446 frequencies, against IEC 60062/60063, IEEE 802.11 and ECC (15)05.
cc -std=c11 -Wall -Wextra -Werror -O1 -fsanitize=address,undefined -I apps/cheatsheets/src \
   test/host/test_cheatsheets.c apps/cheatsheets/src/cs_logic.c -o /tmp/aether_cheatsheets_test -lm
/tmp/aether_cheatsheets_test

# The wM-Bus app's AES and frame reader: FIPS-197, SP 800-38A and RFC 4493
# vectors, wmbusmeters' test telegrams and their published readings.
cc -std=c11 -Wall -Wextra -Werror -O1 -fsanitize=address,undefined -I apps/wmbus/src \
   test/host/test_wmbus.c apps/wmbus/src/wm_aes.c apps/wmbus/src/wm_frame.c apps/wmbus/src/wm_layout.c \
   apps/wmbus/src/wm_records.c apps/wmbus/src/wm_status.c apps/wmbus/src/wm_compact.c -o /tmp/aether_wmbus_test -lm
/tmp/aether_wmbus_test

# LoRaWAN app: frames, commands, address prefixes and intervals against
# lora-packet's and brocaar/lorawan's published vectors, and the radio's turns.
cc -std=c11 -Wall -Wextra -Werror -O1 -fsanitize=address,undefined -I apps/lorawan/src \
   test/host/test_lorawan.c apps/lorawan/src/lw_frame.c apps/lorawan/src/lw_turn.c -o /tmp/aether_lorawan_test
/tmp/aether_lorawan_test

# The APRS app: Ham::APRS::FAP's packets and values, the frequency format's
# examples, damaged packets, and what the app keeps on the card.
cc -std=c11 -Wall -Wextra -Werror -O1 -fsanitize=address,undefined -I apps/aprs/src \
   test/host/test_aprs.c apps/aprs/src/aprs_packet.c apps/aprs/src/aprs_store.c -o /tmp/aether_aprs_test -lm
/tmp/aether_aprs_test

# The Sky app's astronomy: the USNO's rise, set, phase, season and eclipse
# times, JPL Horizons' positions and NASA's catalogue of eclipses; and local
# time worked out from a written date.
cc -std=c11 -Wall -Wextra -Werror -O1 -fsanitize=address,undefined -I apps/sky/src \
   test/host/test_sky.c apps/sky/src/sky_astro.c apps/sky/src/sky_local.c -o /tmp/aether_sky_test -lm
/tmp/aether_sky_test

# Its satellites: SGP4's published vectors, the space station as JPL Horizons
# sees it from Greenwich, and each pass found again second by second.
cc -std=c11 -Wall -Wextra -Werror -O1 -fsanitize=address,undefined -I apps/sky/src \
   test/host/test_sky_orbit.c apps/sky/src/sky_orbit.c apps/sky/src/sky_radio.c apps/sky/src/sky_astro.c \
   -o /tmp/aether_sky_orbit_test -lm
/tmp/aether_sky_orbit_test

# The Sensors app's decoders: rtl_433_tests recordings of 33 weather station
# and tyre sensor models, with the values rtl_433 reads from them. The
# sn_vendor_* units are Flipper's code verbatim (libraries/): its warnings
# are not ours, so they build apart, without -Werror.
SN=apps/sensors/src
for f in sn_vendor_fz sn_vendor_ws sn_vendor_ws_oregon3 sn_vendor_tpms; do
   cc -std=gnu11 -w -O1 -fsanitize=address,undefined -I $SN -c $SN/$f.c -o /tmp/aether_$f.o
done
cc -std=c11 -Wall -Wextra -Werror -O1 -fsanitize=address,undefined -I $SN \
   test/host/test_sensors.c $SN/sn_decode.c $SN/sn_furi.c /tmp/aether_sn_vendor_*.o \
   -o /tmp/aether_sensors_test -lm
/tmp/aether_sensors_test

# The Cell Scanner's receiver against invented cells: a transmitter written
# from the specifications, on a co-processor with virtual time. Each section is
# a process of its own, so they run at once.
CL=apps/cells/src
cc -std=gnu11 -Wall -Wextra -Werror -O2 -fsanitize=address,undefined -fno-sanitize-recover=all \
   -I test/host -I test/host/cells_stubs -I components/os_rf/include \
   -I components/os_appload/include -I $CL \
   test/host/test_cells.c test/host/cells_air.c $CL/cl_sync.c $CL/cl_lte.c $CL/cl_nr.c \
   $CL/cl_code.c $CL/cl_dsp.c $CL/cl_tables.c $CL/cl_rrc.c $CL/cl_gsm.c $CL/cl_g_air.c $CL/cl_n_air.c $CL/cl_nb.c \
   -o /tmp/aether_cells_test -lm -lpthread
cells_pids=
for t in garbage empty weak deaf clock lte25 lte50 lte100 nr scan kept want slow fast moved; do
   /tmp/aether_cells_test $t & cells_pids="$cells_pids $!"
done
for p in $cells_pids; do wait "$p"; done

# Its 2G side: libosmocore's code vectors, TS 44.018's lists, and invented
# beacons from a transmitter written from the specifications.
cc -std=gnu11 -Wall -Wextra -Werror -O2 -fsanitize=address,undefined -fno-sanitize-recover=all \
   -I test/host/cells_stubs -I components/os_rf/include -I sim -I $CL \
   test/host/test_cells_2g.c sim/gsm_air.c $CL/cl_dsp.c -o /tmp/aether_cells_2g_test -lm
/tmp/aether_cells_2g_test

# And its NB-IoT side: messages packed by srsRAN's encoder, and invented cells.
cc -std=gnu11 -Wall -Wextra -Werror -O2 -fsanitize=address,undefined -fno-sanitize-recover=all \
   -I test/host -I test/host/cells_stubs -I components/os_rf/include -I sim -I $CL \
   test/host/test_cells_iot.c sim/nb_air.c $CL/cl_n_air.c $CL/cl_nb.c $CL/cl_code.c $CL/cl_dsp.c $CL/cl_rrc.c \
   $CL/cl_gsm.c $CL/cl_tables.c -o /tmp/aether_cells_iot_test -lm
/tmp/aether_cells_iot_test

# The Drone Detector's receiver against invented drones: a transmitter written
# from the published description, on a co-processor with virtual time.
DR=apps/drones/src
cc -std=gnu11 -Wall -Wextra -Werror -O2 -fsanitize=address,undefined -fno-sanitize-recover=all \
   -I test/host -I test/host/cells_stubs -I components/os_rf/include -I $DR \
   test/host/test_drones.c test/host/drones_air.c $DR/dr_rx.c $DR/dr_code.c $DR/dr_dsp.c \
   $DR/dr_msg.c $DR/dr_track.c $DR/dr_link.c -o /tmp/aether_drones_test -lm
drones_pids=
for t in code frames noise messages new old takeoff several session slow link rounds c5; do
   /tmp/aether_drones_test $t & drones_pids="$drones_pids $!"
done
for p in $drones_pids; do wait "$p"; done

# The DECT Scanner's receiver against invented bases: a transmitter written
# from the standard, on a co-processor with virtual time.
DC=apps/dect/src
cc -std=gnu11 -Wall -Wextra -Werror -O2 -fsanitize=address,undefined -fno-sanitize-recover=all \
   -I test/host -I test/host/cells_stubs -I components/os_rf/include -I components/os_appload/include -I $DC \
   test/host/test_dect.c test/host/dect_air.c $DC/dc_rx.c $DC/dc_dsp.c $DC/dc_msg.c \
   $DC/dc_track.c $DC/dc_book.c -o /tmp/aether_dect_test -lm
dect_pids=
for t in frames noise messages track book search follow closer session; do
   /tmp/aether_dect_test $t & dect_pids="$dect_pids $!"
done
for p in $dect_pids; do wait "$p"; done

mkdir -p /tmp/aether-fmt-i18n
python3 tools/gen-i18n.py components/os_fmt/i18n/T T /tmp/aether-fmt-i18n/os_fmt_i18n_T.inc
python3 tools/gen-i18n.py components/os_words/i18n/OS_W OS_W /tmp/aether-fmt-i18n/os_words_i18n_OS_W.inc
cc -std=gnu11 -Wall -Wextra -Werror -O1 -fsanitize=address,undefined -fno-sanitize-recover=all \
   -I components/os_fmt/include -I components/os_words/include -I components/os_i18n/include \
   -I /tmp/aether-fmt-i18n \
   test/host/test_os_fmt.c components/os_fmt/os_fmt.c components/os_words/os_words.c \
   -o /tmp/aether_osfmt_test -lm
/tmp/aether_osfmt_test

cc -std=c11 -Wall -Wextra -O1 \
   -I components/os_text/include \
   test/host/test_os_text.c components/os_text/os_text.c \
   -o /tmp/aether_ostext_test -lm
/tmp/aether_ostext_test

cc -std=c11 -Wall -Wextra -O1 \
   -I components/conv_engine/include \
   test/host/test_conv_engine.c components/conv_engine/conv_engine.c \
   -o /tmp/aether_conv_test -lm
/tmp/aether_conv_test

cc -std=c11 -Wall -Wextra -O1 \
   -I components/alarm_sched/include \
   test/host/test_alarm_sched.c components/alarm_sched/alarm_sched.c \
   -o /tmp/aether_alarm_test -lm
/tmp/aether_alarm_test

cc -std=c11 -Wall -Wextra -O1 \
   -I components/vcard/include -I components/dirfmt/include \
   test/host/test_vcard.c components/vcard/vcard.c components/dirfmt/dirfmt.c \
   -o /tmp/aether_vcard_test -lm
/tmp/aether_vcard_test

cc -std=c11 -Wall -Wextra -O1 \
   -I components/ical/include -I components/dirfmt/include \
   test/host/test_ical.c components/ical/ical.c components/dirfmt/dirfmt.c \
   -o /tmp/aether_ical_test -lm
/tmp/aether_ical_test

cc -std=c11 -Wall -Wextra -O1 \
   -I components/svc_calendar/include -I components/ical/include -I components/dirfmt/include \
   test/host/test_cal_remind.c components/svc_calendar/cal_remind.c components/ical/ical.c components/dirfmt/dirfmt.c \
   -o /tmp/aether_cal_remind_test -lm
/tmp/aether_cal_remind_test

cc -std=c11 -Wall -Wextra -O1 \
   -I components/codes/include -I components/codes \
   test/host/test_codes.c components/codes/qr_encode.c \
   components/codes/gf256.c components/codes/payload.c \
   -o /tmp/aether_codes_test -lm
/tmp/aether_codes_test

# The reader against the degraded corpus (tools/gen-code-corpus.py), through
# both entry points. Its floors only ever go up. The corpus is generated, not
# committed: a fresh clone (CI) makes it here.
[ -d test/codes/corpus ] || python3 tools/gen-code-corpus.py
cc -std=c11 -Wall -Wextra -O2 \
   -I components/codes/include -I components/codes \
   test/host/test_codes_corpus.c components/codes/*.c \
   -o /tmp/aether_codes_corpus -lm
/tmp/aether_codes_corpus

# A scan told to stop, at points all through the costliest image, and two scans
# running at once.
cc -std=c11 -Wall -Wextra -O2 \
   -I components/codes/include -I components/codes \
   test/host/test_codes_stop.c components/codes/*.c \
   -o /tmp/aether_codes_stop -lm -lpthread
/tmp/aether_codes_stop

cc -std=c11 -Wall -Wextra -O1 \
   -I components/scan_metrics/include \
   test/host/test_scan_metrics.c components/scan_metrics/scan_metrics.c \
   -o /tmp/aether_scan_test -lm
/tmp/aether_scan_test

cc -std=c11 -Wall -Wextra -O1 \
   -I components/ble_adv/include \
   test/host/test_ble_adv.c components/ble_adv/ble_adv.c \
   -o /tmp/aether_bleadv_test -lm
/tmp/aether_bleadv_test

cc -std=c11 -Wall -Wextra -O1 \
   -I components/scan_table/include -I components/ble_adv/include \
   -I components/scan_metrics/include \
   test/host/test_scan_table.c components/scan_table/scan_table.c \
   components/ble_adv/ble_adv.c components/scan_metrics/scan_metrics.c \
   -o /tmp/aether_scantable_test -lm
/tmp/aether_scantable_test

cc -std=c11 -Wall -Wextra -Werror -O1 \
   -I components/ble_adv/include \
   test/host/test_ble_value.c components/ble_adv/ble_value.c \
   -o /tmp/aether_ble_value_test -lm
/tmp/aether_ble_value_test

cc -std=c11 -Wall -Wextra -O1 \
   -I components/svc_scan/include -I components/scan_table/include \
   -I components/ble_adv/include -I components/scan_metrics/include \
   -I components/rid_link/include \
   test/host/test_svc_gatt.c components/svc_scan/svc_gatt.c \
   -o /tmp/aether_gatt_test -lm
/tmp/aether_gatt_test

cc -std=c11 -Wall -Wextra -Werror -O1 -DESP_PLATFORM \
   -I test/host/gatt_stubs -I components/svc_scan/include \
   -I components/coproc/include -I components/scan_table/include \
   -I components/ble_adv/include -I components/scan_metrics/include \
   -I components/rid_link/include \
   test/host/test_svc_gatt_link.c components/svc_scan/svc_gatt.c \
   -o /tmp/aether_gatt_link_test -lm
/tmp/aether_gatt_link_test

# The attitude filter behind the Compass and the Level: handedness, tilt, the
# wrap at north and the gyro's sign, decided against synthetic orientations
# whose answer is known. Three wrong compasses in a row were all sign and axis
# mistakes that no single reading off a phone could tell apart.
cc -std=c11 -Wall -Wextra -O1 \
   -I components/svc_motion/include \
   test/host/test_mag_fusion.c components/svc_motion/mag_fusion.c \
   -o /tmp/aether_magfusion_test -lm
/tmp/aether_magfusion_test

# Where north is: the ellipsoid calibration. The fixtures include samples logged
# off the board -- the sweep whose stored calibration sent the needle to the
# wrong wall, and the same device lying still -- and both must be refused; so
# must a turn made flat on the table, which cannot pin the vertical offset.
cc -std=c11 -Wall -Wextra -O1 \
   -I components/svc_motion/include \
   test/host/test_magcal.c components/svc_motion/magcal.c \
   -o /tmp/aether_magcal_test -lm
/tmp/aether_magcal_test

# The Remote ID container and decode path. Its fixtures are two advertisements
# captured off the air from a real ASTM F3411 transmitter, so a green run here
# means this machine can genuinely read a drone — not that the code agrees with
# itself. libopendroneid is vendored upstream and untouched.
cc -std=c11 -Wall -Wextra -O1 \
   -I components/odid/include -I components/odid/libopendroneid \
   test/host/test_odid.c components/odid/odid_container.c \
   components/odid/libopendroneid/opendroneid.c \
   -o /tmp/aether_odid_test -lm
/tmp/aether_odid_test

# The aircraft table, and the rule that a drone stays out of the Bluetooth
# scanner: the same advertisement must not be counted twice, and a drone 60 m up
# is not a gadget with a distance estimate.
cc -std=c11 -Wall -Wextra -O1 \
   -I components/rid_table/include -I components/odid/include \
   -I components/odid/libopendroneid -I components/svc_scan/include \
   -I components/scan_table/include -I components/ble_adv/include \
   -I components/scan_metrics/include \
   test/host/test_rid_table.c components/rid_table/rid_table.c \
   -I components/rid_link/include \
   components/svc_scan/svc_scan.c components/svc_scan/svc_periph.c components/odid/odid_container.c \
   components/odid/libopendroneid/opendroneid.c components/scan_table/scan_table.c \
   components/ble_adv/ble_adv.c components/scan_metrics/scan_metrics.c \
   -o /tmp/aether_rid_test -lm
/tmp/aether_rid_test

cc -std=c11 -Wall -Wextra -O1 \
   -I components/svc_trackers/include -I components/scan_table/include \
   -I components/ble_adv/include -I components/scan_metrics/include \
   test/host/test_svc_trackers.c components/svc_trackers/svc_trackers.c \
   -o /tmp/aether_trk_test -lm
/tmp/aether_trk_test

cc -std=c11 -Wall -Wextra -O1 \
   -I components/os_svc/include -I components/board/include -I sim/shims -I sim \
   test/host/test_os_svc.c components/os_svc/os_svc.c sim/shims/nvs_shim.c \
   -o /tmp/aether_svc_test

cc -std=c11 -Wall -Wextra -O1 \
   -I components/vendor_db/include \
   test/host/test_vendor_db.c components/vendor_db/vendor_db.c \
   -o /tmp/aether_vdb_test

# The other half of the vendor tables: building them from what IEEE and the
# Bluetooth SIG publish, which the DEVICE now does for itself. Under the
# sanitizers because it parses megabytes of somebody else's CSV, and because a
# quoting bug here does not fail -- it files the wrong company against an OUI
# and the only symptom is a scanner that confidently says the wrong thing.
#
# ONE IMPLEMENTATION, TWO CALLERS. tools/build-vendor-db.sh compiles this same
# file for the host to fill the simulator, because two parsers that have to
# agree about RFC 4180 is a bug waiting to be written.
cc -std=c11 -Wall -Wextra -Werror -O1 -fsanitize=address,undefined \
   -I components/vendor_db/include \
   test/host/test_vendor_build.c components/vendor_db/vendor_build.c \
   -o /tmp/aether_vbuild_test -lm
/tmp/aether_vbuild_test
/tmp/aether_vdb_test
/tmp/aether_svc_test

# ble_adv is the only component that parses bytes from strangers: every length
# inside an advertisement is attacker-controlled. The hostile payloads in its
# test really do reach past the buffer when the bounds checks are removed, so
# run them again under the sanitizers where that is an error rather than a
# quietly wrong answer.
if echo 'int main(void){return 0;}' | \
   cc -fsanitize=address,undefined -x c - -o /tmp/aether_san_probe 2>/dev/null; then
    cc -std=c11 -Wall -Wextra -O1 -g -fsanitize=address,undefined \
       -I components/ble_adv/include \
       test/host/test_ble_adv.c components/ble_adv/ble_adv.c \
       -o /tmp/aether_bleadv_asan -lm
    /tmp/aether_bleadv_asan >/dev/null && echo "ble_adv: clean under ASan+UBSan"
else
    echo "ble_adv: sanitizers unavailable, skipped"
fi

# The string tables are generated from i18n/<PREFIX>/*.json and the generator is
# the check: keys out of order, a format specifier that disagrees with English,
# or a key English does not have all stop the build with the file and the key
# named. Run it over everything here so a bad translation is caught by the test
# suite too, not only by whoever happens to build next.
echo
fail=0
for d in components/*/i18n/*/; do
  [ -d "$d" ] || continue
  python3 tools/gen-i18n.py "$d" "$(basename "$d")" /dev/null || fail=1
done
[ $fail -eq 0 ] && echo "i18n: $(ls -d components/*/i18n/*/ | wc -l | tr -d ' ') tables generate cleanly" || exit 1

cc -std=c11 -Wall -Wextra -Werror -O1 \
   -I components/meshtastic/include \
   test/host/test_meshtastic.c components/meshtastic/mesh_packet.c \
   components/meshtastic/mesh_crypto.c \
   -o /tmp/aether_mesh_test -lm
/tmp/aether_mesh_test
cc -std=c11 -Wall -Wextra -Werror -O1 -fsanitize=address,undefined \
   -I components/meshtastic/include test/host/test_mesh_access.c \
   components/meshtastic/mesh_access.c components/meshtastic/mesh_air_policy.c \
   -o /tmp/aether_meshaccess_test -lm
/tmp/aether_meshaccess_test

# The protobuf codec is hand-written rather than generated (see mesh_proto.h),
# so it runs under the sanitizers with a bounded fuzz: its input arrives from
# strangers over a radio, and "malformed" is not a list anyone thinks of in
# advance.
cc -std=c11 -Wall -Wextra -Werror -O1 -fsanitize=address,undefined \
   -I components/meshtastic/include \
   test/host/test_mesh_proto.c components/meshtastic/mesh_proto.c \
   -o /tmp/aether_meshproto_test -lm
/tmp/aether_meshproto_test

cc -std=c11 -Wall -Wextra -Werror -O1 -fsanitize=address,undefined \
   -DMESH_MSGS_NO_STORE -I components/meshtastic/include \
   test/host/test_mesh_msgs.c components/meshtastic/mesh_msgs.c \
   -o /tmp/aether_meshmsgs_test -lm
/tmp/aether_meshmsgs_test

cc -std=c11 -Wall -Wextra -Werror -O1 -fsanitize=address,undefined \
   -I components/meshtastic/include \
   -DMESH_NODEDB_NO_STORE \
   test/host/test_mesh_nodedb.c components/meshtastic/mesh_nodedb.c components/meshtastic/mesh_hw_model.c \
   -o /tmp/aether_nodedb_test -lm
/tmp/aether_nodedb_test

# Waypoints: the codec against hand-computed bytes, and the store's rules with a
# negative control for each (lock replay, tombstone, backwards clock).
cc -std=c11 -Wall -Wextra -Werror -O1 -fsanitize=address,undefined \
   -DMESH_WPS_NO_STORE -I components/meshtastic/include \
   test/host/test_mesh_waypoints.c components/meshtastic/mesh_waypoints.c \
   components/meshtastic/mesh_proto.c \
   -o /tmp/aether_meshwps_test -lm
/tmp/aether_meshwps_test

cc -std=c11 -Wall -Wextra -Werror -O1 -fsanitize=address,undefined \
   -DMESH_WPS_NO_STORE -I components/meshtastic/include \
   test/host/test_mesh_geofence.c components/meshtastic/mesh_geofence.c \
   components/meshtastic/mesh_waypoints.c components/meshtastic/mesh_proto.c \
   components/meshtastic/mesh_position.c -o /tmp/aether_geofence_test -lm
/tmp/aether_geofence_test

cc -std=c11 -Wall -Wextra -Werror -O1 -fsanitize=address,undefined \
   -I components/meshtastic/include \
   test/host/test_mesh_position.c components/meshtastic/mesh_position.c \
   -o /tmp/aether_meshpos_test -lm
/tmp/aether_meshpos_test

cc -std=c11 -Wall -Wextra -Werror -O1 -fsanitize=address,undefined \
   -I components/meshtastic/include \
   test/host/test_mesh_presets.c components/meshtastic/mesh_presets.c \
   -o /tmp/aether_meshpresets_test -lm
/tmp/aether_meshpresets_test

cc -std=c11 -Wall -Wextra -Werror -O1 -fsanitize=address,undefined \
   -I components/meshtastic/include \
   test/host/test_mesh_router.c components/meshtastic/mesh_router.c \
   components/meshtastic/mesh_packet.c \
   -o /tmp/aether_meshrouter_test -lm
/tmp/aether_meshrouter_test

cc -std=c11 -Wall -Wextra -Werror -O1 -fsanitize=address,undefined \
   -I components/meshtastic/include \
   test/host/test_mesh_telemetry.c components/meshtastic/mesh_telemetry.c \
   components/meshtastic/mesh_proto.c -o /tmp/aether_meshtelemetry_test -lm
/tmp/aether_meshtelemetry_test

# docs/SHELL.md, "The top layer": the rule that makes os_modal stick.
#
# "Outside os_modal, os_notify and os_input, nothing may call
#  lv_obj_create(lv_layer_top())."
#
# One line, and unlike "remember to pin the font" it cannot be forgotten
# quietly.
#
# SEVEN FILES ARE EXEMPT, each for a reason §14, §17 or §25 states rather than
# because they were there first. Every one of them is a FULL SCREEN or something
# floating that must leave the screen live — not a card over a scrim — and
# forcing them through os_modal would mean widening it until it fits everything,
# which is how a shared component becomes a worse version of the bespoke ones it
# replaced.
#
#   os_ring         the ringing alarm or  — a full screen (§14); moved here
#                   timer                   from app_alarms when the timer
#                                           got the same takeover
#   app_calculator  the converter picker  — a full screen (§14)
#   app_launcher    the drag ghost        — a proxy that follows a finger,
#                                           and it has no text at all
#   os_lock         the lock overlay      — a full screen (§17)
#   os_busy         the uninterruptible   — a full screen, and the ONE case
#                   curtain                 where there must be no way out at
#                                           all: it covers a co-processor
#                                           firmware write, which cannot be
#                                           abandoned halfway. A scrim promises
#                                           an exit that would cost a USB-TTL
#                                           adapter and two buttons.
#   os_powermenu    the "Apagando…"       — a full screen; see the note below
#                   curtain
#   os_volume       the V2/AIR volume     — a transient side capsule (§25),
#                   panel                   and a HUD must not be modal. A
#                                           key press would os_modal_open(),
#                                           which closes whatever modal is up
#                                           (a PIN box, a sheet), dims the app
#                                           behind a scrim that eats the next
#                                           tap, and takes os_input's overlay,
#                                           hiding the keyboard mid-word. It
#                                           pins its own font and is not wide
#                                           enough to count as a curtain.
#
# Adding a file here needs a line saying why. Anything else is a bug.
echo "Checking nobody opens the top layer behind os_modal's back…"
# os_volume is the seventh exemption, added: the volume capsule the
# V2/AIR keys raise for 1.8 s. Not a full screen, and that is the point -- the
# music, the camera or the half-typed message underneath stays live.
#
# os_busy is the sixth exemption, added: the curtain over a
# co-processor firmware write. Full screen for the strongest version of the
# same reason as the others -- see the list above.
#
# os_powermenu is the fifth exemption, added: its "Apagando…" curtain
# is a FULL SCREEN and not a card over a scrim. A scrim implies a way out, and by
# the time that screen is up the card is being unmounted and the rails are going
# — there is nothing to go back to. Same class as the ringing alarm and the lock
# overlay. Its MENU is an os_modal SHEET like everything else.
TOP_OFFENDERS=$(grep -rln "lv_obj_create(lv_layer_top())" components 2>/dev/null \
  | grep -vE "components/(os_modal|os_notify|os_input)/" \
  | grep -vE "components/(os_ring/os_ring|app_calculator/app_calculator|app_launcher/app_launcher|os_lock/os_lock|os_powermenu/os_powermenu|os_busy/os_busy|os_volume/os_volume)\.c" \
  || true)
if [ -n "$TOP_OFFENDERS" ]; then
  echo "E layer-top: these build on lv_layer_top() outside the owners and the"
  echo "  seven documented exemptions:"
  echo "$TOP_OFFENDERS" | sed 's/^/    /'
  echo "  Use os_modal_open(). If it genuinely cannot be a card over a scrim,"
  echo "  add it to the exemption list in this file WITH the reason."
  exit 1
fi
echo "layer-top: only os_modal, os_notify, os_input and the seven exemptions"

# The os_store stub, shared by the two tests below that do not want a real
# store. WRITTEN HERE, ABOVE ITS FIRST USE: created after a test that compiles
# against it, it would only work when a previous run had left the file in /tmp,
# and a clean machine would fail the first attempt and pass the second.
cat > /tmp/aether_store_stub.c <<'STUB'
#include <stdbool.h>
#include <stddef.h>
bool os_store_ready(void) { return false; }
bool os_store_write(const char *p, const void *d, size_t n) { (void)p;(void)d;(void)n; return false; }
int  os_store_read(const char *p, void *o, size_t m) { (void)p;(void)o;(void)m; return -1; }
STUB

# Saved Wi-Fi networks. The passwords in there are plain text on purpose and
# under protest, which makes the format's edges matter more, not less.
# NET_CREDS_NO_STORE keeps NVS out. What this tests is the FORMAT -- the thing
# that decides whether a password comes back the way it went in -- and that half
# is pure on purpose, so it can be hammered with no flash and no board. The
# storage half is twenty lines of nvs_get_blob/nvs_set_blob underneath it.
cc -std=c11 -Wall -Wextra -Werror -O1 -fsanitize=address,undefined \
   -DNET_CREDS_NO_STORE \
   -I components/svc_net/include -I components/os_store/include \
   test/host/test_net_creds.c components/svc_net/net_creds.c \
   /tmp/aether_store_stub.c -o /tmp/aether_creds_test -lm
/tmp/aether_creds_test

# THE TILE DOWNLOAD QUEUE'S POLICY, which is a question of ORDER and therefore
# not visible in a screenshot. The only way out of the queue is a worker task,
# so the test includes the translation unit and reads the ring directly.
# Sanitised: the view rectangle arrives unwrapped from the map's arithmetic, so
# its edges go negative across the antimeridian and at the poles.
cc -std=c11 -Wall -Wextra -Werror -O1 -fsanitize=address,undefined \
   -I components/svc_tiles/include -I test/host/tiles_stubs \
   test/host/test_svc_tiles.c test/host/tiles_stubs/stubs.c \
   -o /tmp/aether_tiles_test -lm
/tmp/aether_tiles_test

# The microSD helper. Against a real temporary directory, because what it does
# to a filesystem is the whole component and a mock would test the mock.
# sim/shims for esp_timer: the bounded directory walk needs a clock, and the
# walk is what a card full of map tiles made necessary.
cc -std=c11 -Wall -Wextra -Werror -O1 -fsanitize=address,undefined \
   -I components/os_storage/include -I sim/shims \
   test/host/test_os_storage.c components/os_storage/os_storage.c \
   sim/shims/idf_shim.c \
   -o /tmp/aether_storage_test -lm
/tmp/aether_storage_test

# Replacing a file without losing it (os_save.h), under POSIX rename() and
# FatFs's, and what is there after a cut at each step.
for mode in posix fat; do
  rn=""; extra=""
  if [ "$mode" = fat ]; then rn="-Drename=fat_rename"; extra="test/host/appdata_fat_rename.c"; fi
  cc -std=c11 -Wall -Wextra -Werror -O1 -fsanitize=address,undefined -I components/os_storage/include \
     -c components/os_storage/os_save.c $rn -o /tmp/aether_save_$mode.o
  cc -std=c11 -Wall -Wextra -Werror -O1 -fsanitize=address,undefined -DSAVE_RENAME="\"$mode\"" \
     -I components/os_storage/include test/host/test_os_save.c /tmp/aether_save_$mode.o $extra \
     -o /tmp/aether_save_test_$mode
  /tmp/aether_save_test_$mode
done

# An app's data files (os_appdata.h): names, and the atomic replace with what
# a read returns after a cut at each step. Twice: POSIX rename(), and FatFs's,
# which refuses an existing target, as the card's does.
for mode in posix fat; do
  rn=""; extra=""
  if [ "$mode" = fat ]; then rn="-Drename=fat_rename"; extra="test/host/appdata_fat_rename.c"; fi
  cc -std=c11 -Wall -Wextra -Werror -O1 -fsanitize=address,undefined -DAPPDATA_RENAME="\"$mode\"" \
     -I components/os_appload -I components/os_appload/include -I components/os_storage/include -I sim/shims \
     -c components/os_storage/os_save.c $rn -o /tmp/aether_appdata_$mode.o
  cc -std=c11 -Wall -Wextra -Werror -O1 -fsanitize=address,undefined -DAPPDATA_RENAME="\"$mode\"" \
     -I components/os_appload -I components/os_appload/include -I components/os_storage/include -I sim/shims \
     test/host/test_appdata.c components/os_appload/appload_data.c /tmp/aether_appdata_$mode.o components/os_storage/os_storage.c \
     sim/shims/idf_shim.c $extra -o /tmp/aether_appdata_test_$mode -lm
  /tmp/aether_appdata_test_$mode
done

# The identity cache. os_store is stubbed: the table and the file format are
# what is under test, and they are pure.
cc -std=c11 -Wall -Wextra -Werror -O1 -fsanitize=address,undefined \
   -I components/ident_cache/include -I components/os_store/include \
   test/host/test_ident_cache.c components/ident_cache/ident_cache.c \
   /tmp/aether_store_stub.c -o /tmp/aether_ident_test -lm
/tmp/aether_ident_test

# The power button's state machine, which is a pure function of (pressed, now_ms)
# precisely so the awkward cases can be produced here: a bounce, a press that was
# already down when the device booted, and the 49.7-day tick wrap.
cc -std=c11 -Wall -Wextra -Werror -O1 -fsanitize=address,undefined \
   -I components/os_power/include \
   test/host/test_pwrbtn.c components/os_power/os_pwrbtn.c \
   -o /tmp/aether_pwrbtn_test -lm
/tmp/aether_pwrbtn_test

# The keyboard LEDs: winks that survive a held remote, a replay too short to
# see without a hold, and the same tick wrap.
cc -std=c11 -Wall -Wextra -Werror -O1 -fsanitize=address,undefined \
   -I components/os_kbdled/include \
   test/host/test_kbdled_policy.c components/os_kbdled/os_kbdled_policy.c \
   -o /tmp/aether_kbdled_test -lm
/tmp/aether_kbdled_test

# The one directory walk the three card browsers share. Under ASan because its
# reason for existing is the path join: a truncated dir+"/"+name stats a
# DIFFERENT file, silently, and the test drives a name long enough to trigger it.
cc -std=c11 -Wall -Wextra -Werror -O1 -fsanitize=address,undefined \
   -I components/os_dirwalk/include \
   -I components/os_text/include \
   test/host/test_dirwalk.c components/os_dirwalk/os_dirwalk.c \
   components/os_text/os_text.c \
   -o /tmp/aether_dirwalk_test -lm
/tmp/aether_dirwalk_test

# The P4<->co-processor framing. Under ASan because the COBS decoder's whole job
# is to survive a truncated frame without reading past the buffer, and a bounds
# check nobody stresses is a comment.
cc -std=c11 -Wall -Wextra -Werror -O1 -fsanitize=address,undefined \
   -I components/rid_link/include \
   test/host/test_rid_link.c components/rid_link/rid_link.c \
   -o /tmp/aether_ridlink_test -lm
/tmp/aether_ridlink_test

# The co-processor SDR's arithmetic: a burst of baseband to dBFS per step of a
# sweep, against a direct DFT, Parseval and the bin a carrier must land on.
cc -std=c11 -Wall -Wextra -Werror -O1 -fsanitize=address,undefined -D_DEFAULT_SOURCE \
   -I components/sdr_dsp/include \
   test/host/test_sdr_dsp.c components/sdr_dsp/sdr_dsp.c \
   -o /tmp/aether_sdr_dsp_test -lm
/tmp/aether_sdr_dsp_test

# Every mesh host suite, including independent 2.8.2 security vectors.
python3 test/host/run_mesh_security.py --all

# `.sub` files: Flipper's format over OUR Storage shim and OUR FuriString. The
# format code is upstream's and is not what is under test -- the layer beneath
# it is, and if that is wrong a saved signal is silently unreadable both here
# and on a Flipper. -std=c2x for their one-argument static_assert; _ATTRIBUTE is
# newlib's, absent on this host; the prefix headers are what ESP-IDF's build
# gives these sources.
cc -std=c2x -w -O1 \
   '-D_ATTRIBUTE(x)=__attribute__(x)' -Dmalloc=flipper_core_alloc \
   -include components/flipper_core/shim/furi.h -include string.h -include stdio.h \
   -I test/host/flipper_host -I components/flipper_core/shim \
   -I libraries/flipper-subghz -I libraries/flipper-subghz/lib \
   test/host/test_subghz_sub.c \
   components/flipper_core/flipper_furi_string.c \
   components/flipper_core/flipper_storage.c \
   libraries/flipper-subghz/lib/flipper_format/flipper_format.c \
   libraries/flipper-subghz/lib/flipper_format/flipper_format_stream.c \
   libraries/flipper-subghz/lib/toolbox/stream/stream.c \
   libraries/flipper-subghz/lib/toolbox/stream/stream_cache.c \
   libraries/flipper-subghz/lib/toolbox/stream/string_stream.c \
   libraries/flipper-subghz/lib/toolbox/stream/file_stream.c \
   libraries/flipper-subghz/lib/toolbox/stream/buffered_file_stream.c \
   libraries/flipper-subghz/lib/toolbox/hex.c \
   libraries/flipper-subghz/lib/toolbox/strint.c \
   -o /tmp/aether_sub_test
/tmp/aether_sub_test

# Real offline protocol decoding, using hand-authored known-answer timings.
python3 test/host/run_subghz.py
cc -std=c11 -Wall -Wextra -O1 \
   -I components/app_subghz -I components/board/include \
   test/host/test_subghz_detection.c components/app_subghz/subghz_detection.c \
   -o /tmp/aether_subghz_detection_test
/tmp/aether_subghz_detection_test
cc -std=c11 -Wall -Wextra -Werror -O1 -I components/subghz_library/include -I components/os_storage/include \
   components/subghz_library/subghz_library.c components/os_storage/os_save.c test/host/test_subghz_library.c \
   -o /tmp/aether_subghz_library_test
/tmp/aether_subghz_library_test

# Run the same independently authored index vectors against FAT rename rules.
cc -std=c11 -Wall -Wextra -Werror -O1 -I components/os_storage/include \
   -Drename=sg_test_fat_rename -c components/os_storage/os_save.c \
   -o /tmp/aether_subghz_library_fat.o
cc -std=c11 -Wall -Wextra -Werror -O1 -I components/subghz_library/include \
   -I components/os_storage/include \
   components/subghz_library/subghz_library.c /tmp/aether_subghz_library_fat.o test/host/test_subghz_library.c \
   -o /tmp/aether_subghz_library_fat_test
/tmp/aether_subghz_library_fat_test

# AIR infrared codecs and .ir validation, against independent wire vectors.
python3 test/host/run_infrared.py

# LR2021 I/Q: the FSK pairs lora_fsk_iq.c writes, against arithmetic, and the
# numbers board_lora_iq.cpp hands lr2021-sdr's library, run through the library
# against its chip simulator.
cc -std=c11 -Wall -Wextra -Werror -O1 \
   -I components/board -I libraries/lr2021-iq/include \
   test/host/test_lora_iq.c components/board/lora_fsk_iq.c \
   libraries/lr2021-iq/src/lr2021_iq.c libraries/lr2021-iq/src/lr2021_iq_dev.c \
   libraries/lr2021-iq/src/lr2021_iq_tx.c libraries/lr2021-iq/src/lr2021_sim.c \
   -o /tmp/aether_lora_iq_test -lm
/tmp/aether_lora_iq_test
