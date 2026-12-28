#!/usr/bin/env bash
# The app's sockets, TLS and ping (test_appload_net.c), with the sanitizers and
# against openssl's server. From the repository's root.
set -euo pipefail
idf="${IDF_PATH:-$HOME/.espressif/v5.5.5/esp-idf}/components/mbedtls/mbedtls"
work=$(mktemp -d)
server=""
trap '[ -z "$server" ] || kill "$server" 2>/dev/null; rm -rf "$work"' EXIT

# mbedTLS from ESP-IDF, as the simulator takes it: the implementation the
# firmware compiles. Not ours to sanitize.
mkdir "$work/mbedtls"
jobs=$(getconf _NPROCESSORS_ONLN)
(cd "$work/mbedtls" && printf '%s\n' "$idf"/library/*.c | xargs -n 8 -P "$jobs" cc -w -O1 -I "$idf/include" -I "$idf/library" -c)
ar rcs "$work/libmbedtls.a" "$work"/mbedtls/*.o 2>/dev/null

# An authority of its own, and a server it vouches for.
cd "$work"
openssl req -x509 -newkey rsa:2048 -nodes -days 2 -subj /CN=TestCA -keyout ca.key -out ca.pem 2>/dev/null
openssl req -newkey rsa:2048 -nodes -subj /CN=aether.test -keyout server.key -out server.csr 2>/dev/null
printf 'subjectAltName=DNS:aether.test\n' > san
openssl x509 -req -in server.csr -CA ca.pem -CAkey ca.key -CAcreateserial -days 2 -extfile san -out server.pem 2>/dev/null
openssl x509 -in server.pem -noout -fingerprint -sha256 | sed 's/.*=//' > fingerprint
port=$((20000 + RANDOM % 20000))
openssl s_server -accept "$port" -cert server.pem -key server.key -alpn mqtt -rev -quiet >/dev/null 2>&1 &
server=$!
cd - >/dev/null
sleep 1

for san in address,undefined thread; do
  cc -std=gnu11 -Wall -Wextra -Werror -O1 -g -fsanitize=$san -I components/os_appload -I components/os_appload/include \
     -I components/os_i18n/include -I components/svc_net/include -I sdk/include -I test/host/appload_stubs \
     -I sim/shims -isystem "$idf/include" test/host/test_appload_net.c \
     components/os_appload/appload_net.c components/os_appload/appload_tls.c components/os_appload/appload_ping.c \
     sim/shims/idf_shim.c "$work/libmbedtls.a" -o "$work/test" -lm -lpthread
  TLS_DIR="$work" TLS_PORT="$port" "$work/test"
done
