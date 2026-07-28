#!/usr/bin/env bash
# Host tests — no ESP-IDF, no board. Run: ./test/host/run.sh
set -e
cd "$(dirname "$0")/../.."
cc -std=c11 -Wall -Wextra -O1 \
   -I components/svc_gnss/include \
   test/host/test_gnss_parser.c components/svc_gnss/gnss_parser.c \
   -o /tmp/aether_gnss_test -lm
/tmp/aether_gnss_test

cc -std=c11 -Wall -Wextra -O1 \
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
   -I components/scan_metrics/include \
   test/host/test_scan_metrics.c components/scan_metrics/scan_metrics.c \
   -o /tmp/aether_scan_test -lm
/tmp/aether_scan_test
