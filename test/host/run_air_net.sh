#!/usr/bin/env bash
set -eu
cd "$(dirname "$0")/../.."
cc -std=c11 -Wall -Wextra -Werror -O1 -fsanitize=address,undefined \
    -I components/svc_net/include -I components/os_setup/include \
    test/host/test_air_net.c components/svc_net/net_air.c \
    -o /tmp/aether_air_net_test
/tmp/aether_air_net_test
