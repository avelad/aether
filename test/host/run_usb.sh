#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/../.."
task_tmp=$(mktemp -d /tmp/aether-usb-test.XXXXXX)
trap 'rm -rf "$task_tmp"' EXIT
c++ -std=c++17 -Wall -Wextra -Werror -fsanitize=address,undefined \
    -I components/board test/host/test_usb_power.cpp -o "$task_tmp/power"
"$task_tmp/power"
c++ -std=c++17 -Wall -Wextra -Werror -pthread -fsanitize=address,undefined \
    -I test/host/usb_stubs -I sim/shims -I components/svc_usb_host/include \
    components/svc_usb_host/usb_host_service.cpp test/host/test_usb_host.cpp \
    -o "$task_tmp/host"
"$task_tmp/host"
