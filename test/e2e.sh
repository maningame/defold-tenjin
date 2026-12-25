#!/usr/bin/env bash
# Everything that runs without a device: host tests, the Java bridge against the SDK, the example end to end on
# headless Linux against tools/mock_s2s.js, built with the stand-in SDK of example/e2e.appmanifest. With a platform
# it only builds the example for it, with the real SDK. Builds go through the Defold build server.
#
#   test/e2e.sh                  host, java and linux
#   test/e2e.sh linux [group]    the end-to-end run alone, or one group of its steps
#   test/e2e.sh arm64-android    a release build for a phone; also armv7-android, arm64-ios
#
# Needs java, javac, node, curl, unzip, openssl, python3, g++, lua5.1. BOB is bob.jar 1.14.2. Temporary files go to WORK.

set -eo pipefail

cd "$(dirname "$0")/.."

export WORK=${WORK:-/var/tmp/tenjin-test}
BOB=${BOB:-$HOME/.cache/defold-cli/bob/1.14.2/bob.jar}
BUILD_SERVER=${BUILD_SERVER:-https://build.defold.com}
PORT=${PORT:-8792}
TARGET=${1:-all}
mkdir -p "$WORK"

if [ "$TARGET" = all ]; then
  test/host.sh
  test/java.sh
fi

bob() { # bob <name> <platform> <variant> <bob arguments...>
  local name=$1 platform=$2 variant=$3
  shift 3
  # A copy of the project: bobs of several targets may run at once. bob keeps its temporary files apart, too: two
  # bobs sharing /tmp have lost each other's downloads
  local project=$WORK/project-$name
  rm -rf "$project" "$WORK/bob-tmp-$name" "$WORK/$name"
  mkdir -p "$project" "$WORK/bob-tmp-$name"
  cp -r game.project .defignore example input tenjin test "$project/"
  # For test/e2e.settings: bob 1.14.1 takes ssl_certificates only from the project, not from builtins
  unzip -p "$BOB" lib/builtins.zip > "$WORK/bob-tmp-$name/builtins.zip"
  unzip -p "$WORK/bob-tmp-$name/builtins.zip" builtins/ca-certificates/cacert.pem > "$project/example/cacert.pem"

  if ! (cd "$project" && java -Djava.io.tmpdir="$WORK/bob-tmp-$name" -jar "$BOB" --platform "$platform" \
    --architectures "$platform" --variant "$variant" --archive --build-server "$BUILD_SERVER" "$@" \
    --bundle-output "$WORK/$name" resolve build bundle) > "$WORK/$name.log" 2>&1; then
    grep -v '^ *[0-9]*% ' "$WORK/$name.log" | tail -30
    return 1
  fi
}

case "$TARGET" in
  all | linux) ;;
  *-android)
    bob "$TARGET" "$TARGET" release --bundle-format apk
    ls "$WORK/$TARGET"/*/*.apk
    exit 0
    ;;
  *-ios)
    # Without a signature bob leaves the .app
    bob "$TARGET" "$TARGET" release
    ls -d "$WORK/$TARGET"/*.app
    exit 0
    ;;
  *)
    echo "unknown target $TARGET"
    exit 1
    ;;
esac

echo "== headless Linux, stand-in SDK"
bob linux x86_64-linux headless --settings test/e2e.settings
ENGINE=$(ls "$WORK"/linux/*/*.x86_64)

# The steps run in groups side by side, each with a server, a home folder and a log of its own
group() { # group <name> <port offset>
  NAME=$1
  G=$WORK/e2e-$1
  GPORT=$((PORT + $2))
  LOG=$G/s2s.jsonl
  URL=http://127.0.0.1:$GPORT/v0/purchase
  RUN_ENGINE=$ENGINE
  MOCK=
  rm -rf "$G"
  mkdir -p "$G/home"
  : > "$LOG"
  trap stop_mock EXIT
}

start_mock() { # start_mock [arguments of mock_s2s.js]
  node tools/mock_s2s.js --port "$GPORT" --log "$LOG" --mode ok "$@" > "$G/mock.log" 2>&1 &
  MOCK=$!

  for _ in $(seq 50); do
    (exec 3<> "/dev/tcp/127.0.0.1/$GPORT") 2> /dev/null && return
    sleep 0.1
  done

  echo "the mock server does not start"
  return 1
}

stop_mock() {
  if [ -n "$MOCK" ]; then
    kill "$MOCK" 2> /dev/null || true
    wait "$MOCK" 2> /dev/null || true
    MOCK=
  fi
}

mode() {
  curl -s "http://127.0.0.1:$GPORT/control?mode=$1" > /dev/null
}

run() { # run <step> [engine arguments]: the example exits 0 when the step passed; its log goes to <step>.log
  local step=$1 status=0
  shift
  (cd "$(dirname "$RUN_ENGINE")" && HOME="$G/home" timeout 90 "$RUN_ENGINE" --config=test.e2e="$step" \
    --config=tenjin.sdk_key=E2EKEY --config=tenjin.test_url="$URL" "$@" > "$G/$step.log" 2>&1) || status=$?
  grep -a "E2E [OF]" "$G/$step.log" | sed "s/^.*E2E/$NAME:/" || echo "$NAME: FAIL $step: no result (exit $status)"

  # The body of an error repeats the request: neither the key nor the ids may be in the log. The stand-in SDK logs
  # the customer id itself
  if grep -av "fake sdk" "$G/$step.log" | grep -aqE "E2EKEY|00000000-0000-4000-8000|e2e-user"; then
    echo "$NAME: FAIL $step: the key or an id is in the log"
    return 1
  fi

  [ "$status" = 0 ]
}

# Every purchase reached the server as many times as expected ({"gold_x": 1}), and every request is well formed
requests() {
  node -e '
const lines = require("fs").readFileSync(process.argv[1], "utf8").split("\n").filter(Boolean).map((l) => JSON.parse(l))
const expected = JSON.parse(process.argv[2])
const count = {}
const problems = []
for (const line of lines) {
  const p = line.params
  count[p.product_id] = (count[p.product_id] || 0) + 1
  if (line.problems.length) problems.push(p.product_id + ": " + line.problems.join(", "))
  if (p.api_key !== "E2EKEY") problems.push("api_key")
  if (p.customer_user_id !== "e2e-user") problems.push("customer_user_id " + p.customer_user_id)
  if (p.analytics_installation_id !== "00000000-0000-4000-8000-000000000001") problems.push("installation id")
  if (p.advertising_id !== "00000000-0000-4000-8000-0000000000aa") problems.push("advertising id")
  if (p.currency !== "RUB" || p.price !== "99" || p.quantity !== "1") problems.push("purchase fields")
}
for (const [id, n] of Object.entries(expected)) if ((count[id] || 0) !== n) problems.push(id + " " + (count[id] || 0) + " times, expected " + n)
for (const id of Object.keys(count)) if (!(id in expected)) problems.push("unexpected " + id)
console.log(process.argv[3] + (problems.length ? ": FAIL " + problems.join("; ") : ": " + lines.length + " requests, each purchase as often as the rules say"))
process.exit(problems.length ? 1 : 0)
' "$LOG" "$1" "$NAME"
}

queue() { # the saved queue of the group
  cat "$(find "$G/home" -name tenjin_s2s)"
}

group_queue() {
  group queue 0
  start_mock
  run send
  stop_mock
  run offline
  start_mock
  run resend
  mode error
  run unknown
  mode ok
  run stay_unknown
  run force
  mode error
  run unknown
  mode ok
  run resend_unknown --config=tenjin.s2s_retry_unknown=1
  stop_mock

  # The stand-in SDK got the calls in order: create, customer id, consent, connect, then the calls of the step
  grep -ao 'fake sdk: .*' "$G/send.log" | head -7 > "$G/send.calls"
  cat > "$G/send.expected" <<'CALLS'
fake sdk: create app_store=googleplay cache_events=1
fake sdk: customer_user_id e2e-user
fake sdk: consent 1
fake sdk: connect
fake sdk: event example_open
fake sdk: event levelup 3
fake sdk: purchase gold_store USD 1 0.99 receipt=19 signature=4 transaction=
CALLS
  diff -u "$G/send.expected" "$G/send.calls"
  echo "$NAME: SDK calls in order"
  grep -aq "SSL verification enabled" "$G/send.log" || { echo "$NAME: FAIL ssl_certificates of the example"; return 1; }
  requests '{"gold_send_1": 1, "gold_send_2": 1, "gold_offline": 1, "gold_unknown": 4}'
}

group_consent() {
  group consent 1
  start_mock
  run refused
  requests '{}'
  run revoked
  requests '{"gold_before": 1}'
}

group_slow() {
  group slow 2
  start_mock
  mode hang
  run hang
  mode trickle
  run trickle
}

group_answers() {
  group answers 3
  start_mock
  mode keepalive
  run keepalive
  mode reset
  run reset
  requests '{"gold_keepalive": 1, "gold_reset": 1}'
}

quit_in_time() { # quit_in_time <status the purchase must be saved with>
  local line start
  start=$(date +%s)
  run quit

  # The step takes 1.5 s in the engine; waiting for the network would add 10 to 15
  if [ $(($(date +%s) - start)) -gt 6 ]; then
    echo "$NAME: FAIL closing took $(($(date +%s) - start)) s"
    return 1
  fi

  line=$(queue | tail -1)

  if ! grep -q "status=$1" <<< "$line"; then
    echo "$NAME: FAIL the purchase is not $1: $line"
    return 1
  fi

  echo "$NAME: closed, the purchase is $1"
}

group_quit() {
  group quit 4
  start_mock
  mode hang
  quit_in_time unknown

  # Still connecting, so nothing has left
  stop_mock
  rm -rf "$G/home"
  mkdir -p "$G/home"
  python3 tools/stalled_port.py "$GPORT" > "$G/stalled.log" &
  MOCK=$!
  sleep 0.5
  quit_in_time pending
}

group_tls() {
  group tls 5
  openssl req -x509 -newkey rsa:2048 -nodes -days 2 -subj /CN=localhost -addext subjectAltName=DNS:localhost \
    -keyout "$G/key.pem" -out "$G/cert.pem" 2> /dev/null
  openssl req -x509 -newkey rsa:2048 -nodes -days 2 -subj /CN=other -keyout "$G/other-key.pem" \
    -out "$G/other.pem" 2> /dev/null
  # The engine (1.14.3-beta too) hands mbedtls a buffer without the closing zero it needs, so a small file may fail to
  # load; one over the mmap threshold of malloc is followed by zeros
  for file in cert other; do
    { cat "$G/$file.pem"; head -c 200001 /dev/zero | tr '\0' '\n'; } > "$G/$file-padded.pem"
  done

  start_mock --cert "$G/cert.pem" --key "$G/key.pem"
  URL=https://localhost:$GPORT/v0/purchase

  # The engine reads the certificates of network.ssl_certificates from ssl_keys.pem next to itself
  cp -r "$(dirname "$ENGINE")" "$G/engine"
  RUN_ENGINE=$G/engine/$(basename "$ENGINE")
  cp "$G/other-padded.pem" "$G/engine/ssl_keys.pem"
  run offline
  grep -aq "SSL verification enabled" "$G/offline.log" || { echo "$NAME: FAIL verification is off"; return 1; }
  requests '{}'
  echo "$NAME: a server with an unknown certificate gets nothing"
  cp "$G/cert-padded.pem" "$G/engine/ssl_keys.pem"
  run resend
  requests '{"gold_offline": 1}'
}

PIDS=
for name in ${2:-queue consent slow answers quit tls}; do
  ("group_$name") > "$WORK/e2e-$name.log" 2>&1 &
  PIDS="$PIDS $name:$!"
done

FAILED=
for item in $PIDS; do
  wait "${item#*:}" || FAILED="$FAILED ${item%%:*}"
  cat "$WORK/e2e-${item%%:*}.log"
done

[ -z "$FAILED" ] || { echo "failed:$FAILED"; exit 1; }
echo "all tests passed"
