#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/../.."
cc -std=c11 -D_DARWIN_C_SOURCE -D_GNU_SOURCE -Wall -Wextra -Werror -O1 -g \
  -fsanitize=address,undefined -I components/file_ops/include \
  test/host/test_file_ops.c components/file_ops/file_ops.c -o /tmp/aether-file-ops-test -pthread
/tmp/aether-file-ops-test
cc -std=c11 -D_DARWIN_C_SOURCE -D_GNU_SOURCE -Wall -Wextra -Werror -O1 -g \
  -fsanitize=address,undefined -I components/file_ops/include \
  -DFILE_OPS_FAT_FSTAT -DFILE_OPS_FSTAT=file_ops_test_fstat \
  -include test/host/file_ops_fat_fstat.h \
  test/host/test_file_ops.c components/file_ops/file_ops.c -o /tmp/aether-file-ops-fat-test -pthread
/tmp/aether-file-ops-fat-test
