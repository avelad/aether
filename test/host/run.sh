#!/usr/bin/env bash
# Host tests — no ESP-IDF, no board. Run: ./test/host/run.sh
set -e
cd "$(dirname "$0")/../.."
cc -std=c11 -Wall -Wextra -O1 \
   -I components/svc_gnss/include \
   test/host/test_gnss_parser.c components/svc_gnss/gnss_parser.c \
   -o /tmp/aether_gnss_test -lm
/tmp/aether_gnss_test
