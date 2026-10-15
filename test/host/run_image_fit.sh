#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/../.."
cc -std=c11 -D_POSIX_C_SOURCE=200809L -Wall -Wextra -Werror -O1 \
   -fsanitize=address,undefined -g \
   -I test/host/image_fit_stubs -I sim/shims \
   -I components/board/include -I components/image_decode/include \
   test/host/test_image_fit.c components/image_decode/image_file.c \
   -o /tmp/aether_image_fit_test
/tmp/aether_image_fit_test
