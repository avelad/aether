#!/usr/bin/env bash
# The app's sockets, TLS and ping (test_appload_net.c) against openssl's server,
# its HTTP and WebSockets (test_appload_web.c) against Python's, and its server
# (test_appload_server.c) against server_client.py; connections, the local
# network and sdk/lib/mqtt (test_appload_lan.c) against mqtt_broker.py; with the
# sanitizers.
# An argument runs only those: "server". From the repository's root.
set -euo pipefail
components="${IDF_PATH:-$HOME/.espressif/v5.5.5/esp-idf}/components"
idf="$components/mbedtls/mbedtls"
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
cc -w -O1 -g -I "$components/http_parser" -c "$components/http_parser/http_parser.c" -o "$work/http_parser.o"
sleep 1

A=components/os_appload
common=(-std=gnu11 -Wall -Wextra -Werror -O1 -g -I $A -I $A/include -I components/os_i18n/include
  -I components/svc_net/include -I components/os_storage/include -I sdk/include -I test/host/appload_stubs
  -I sim/shims -isystem "$idf/include" -isystem "$components/http_parser")

net() { # sanitizer
  cc "${common[@]}" -fsanitize="$1" test/host/test_appload_net.c \
     $A/appload_net.c $A/appload_tls.c $A/appload_ping.c \
     sim/shims/idf_shim.c "$work/libmbedtls.a" -o "$work/net-$1" -lm -lpthread
  TLS_DIR="$work" TLS_PORT="$port" "$work/net-$1"
}

web() { # sanitizer; its server keeps what each WebSocket said, so one each
  local dir="$work/web-$1" code=0
  mkdir "$dir"
  cp "$work/ca.pem" "$work/fingerprint" "$dir"
  python3 test/host/web_server.py "$work/server.pem" "$work/server.key" "$dir/ports" &
  local peer=$!
  cc "${common[@]}" -fsanitize="$1" test/host/test_appload_web.c \
     $A/appload_web.c $A/appload_request.c components/os_storage/os_save.c $A/appload_ws.c $A/appload_wsframe.c $A/appload_net.c $A/appload_tls.c \
     sim/shims/idf_shim.c "$work/http_parser.o" "$work/libmbedtls.a" -o "$dir/test" -lm -lpthread || code=$?
  while [ ! -e "$dir/ports" ] && kill -0 "$peer"; do sleep 0.1; done
  [ "$code" != 0 ] || WEB_DIR="$dir" "$dir/test" || code=$?
  kill "$peer"
  return "$code"
}

server() { # sanitizer; the client is the judge
  local dir="$work/server-$1/www" code=0
  mkdir -p "$dir"
  cc "${common[@]}" -fsanitize="$1" test/host/test_appload_server.c \
     $A/appload_web.c $A/appload_server.c $A/appload_ws.c $A/appload_wsframe.c $A/appload_net.c $A/appload_tls.c \
     sim/shims/idf_shim.c "$work/http_parser.o" "$work/libmbedtls.a" -o "$work/server-$1/test" -lm -lpthread || return 1
  local at=$((port + 1))
  [ "$1" != thread ] || at=$((port + 3))
  SERVER_DIR="$dir" SERVER_PORT="$at" "$work/server-$1/test" &
  local app=$!
  python3 test/host/server_client.py "$dir" "$at" || code=$?
  wait "$app" || code=$?
  return "$code"
}

lan() { # sanitizer
  local dir="$work/lan-$1" code=0
  mkdir "$dir"
  cp "$work/ca.pem" "$dir"
  python3 test/host/mqtt_broker.py "$dir" &
  local peer=$!
  cc "${common[@]}" -I components/svc_netscan/include -I sdk/lib/mqtt -fsanitize="$1" test/host/test_appload_lan.c \
     sdk/lib/mqtt/mqtt.c $A/appload_web.c $A/appload_conn.c $A/appload_lan.c $A/appload_net.c $A/appload_tls.c \
     sim/shims/idf_shim.c "$work/http_parser.o" "$work/libmbedtls.a" -o "$dir/test" -lm -lpthread || code=$?
  while [ ! -e "$dir/broker.port" ] && kill -0 "$peer"; do sleep 0.1; done
  [ "$code" != 0 ] || TLS_DIR="$dir" TLS_PORT="$port" "$dir/test" || code=$?
  kill "$peer"
  return "$code"
}

# At once: they spend their time waiting. Each one's output stays together.
jobs=()
for test in ${1:-net web server lan}; do
  for san in address,undefined thread; do
    "$test" "$san" > "$work/$test-$san.log" 2>&1 &
    jobs+=("$!:$work/$test-$san.log")
  done
done
failed=0
for job in "${jobs[@]}"; do
  wait "${job%%:*}" || failed=1
  cat "${job#*:}"
done
exit "$failed"
