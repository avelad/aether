#!/usr/bin/env bash
set -eu
cd "$(dirname "$0")/../.."
cc -std=c11 -Wall -Wextra -Werror -O1 -I components/os_volume/include \
    test/host/test_volume_policy.c components/os_volume/volume_policy.c \
    -o /tmp/aether_volume_policy_test
/tmp/aether_volume_policy_test
