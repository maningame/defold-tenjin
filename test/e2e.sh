#!/usr/bin/env bash
# Everything that runs without a device: host tests, the Java bridge against the SDK, and the example end to
# end on headless Linux against tools/mock_s2s.js, built with the stand-in SDK of example/e2e.appmanifest.
# Builds go through the Defold build server.
#
#   test/e2e.sh
#
# Needs java, javac, node, curl, g++, lua5.1. BOB is bob.jar 1.14.1. Temporary files go to WORK.

set -eo pipefail

cd "$(dirname "$0")/.."

export WORK=${WORK:-/var/tmp/tenjin-test}
BOB=${BOB:-$HOME/.cache/defold-cli/bob/1.14.1/bob.jar}
BUILD_SERVER=${BUILD_SERVER:-https://build.defold.com}
# bob keeps its temporary files apart: two bobs sharing /tmp have lost each other's downloads
BOB_TMP=$WORK/bob-tmp
PORT=${PORT:-8792}
mkdir -p "$WORK"

test/host.sh
test/java.sh

echo "== headless Linux, stand-in SDK"
OUT=$WORK/linux
rm -rf "$OUT"

rm -rf "$BOB_TMP"
mkdir -p "$BOB_TMP"

if ! java -Djava.io.tmpdir="$BOB_TMP" -jar "$BOB" --platform x86_64-linux --variant headless --archive --build-server "$BUILD_SERVER" \
  --settings test/e2e.settings --bundle-output "$OUT" resolve build bundle > "$WORK/linux.log" 2>&1; then
  grep -v '^ *[0-9]*% ' "$WORK/linux.log" | tail -30
  exit 1
fi

ENGINE=$(ls "$OUT"/*/*.x86_64)
HOME_DIR=$WORK/home
LOG=$WORK/s2s.jsonl
rm -rf "$HOME_DIR"
mkdir -p "$HOME_DIR"
: > "$LOG"
MOCK=

start_mock() {
  node tools/mock_s2s.js --port "$PORT" --log "$LOG" --mode ok > "$WORK/mock.log" 2>&1 &
  MOCK=$!
  sleep 0.5
}

stop_mock() {
  kill "$MOCK" 2>/dev/null || true
  wait "$MOCK" 2>/dev/null || true
}

trap stop_mock EXIT

mode() {
  curl -s "http://127.0.0.1:$PORT/control?mode=$1" > /dev/null
}

run() { # run <step>: the example exits 0 when the step passed; its log goes to $WORK/<step>.log
  local status=0
  (cd "$(dirname "$ENGINE")" && HOME="$HOME_DIR" timeout 90 "$ENGINE" --config=test.e2e="$1" \
    --config=tenjin.sdk_key=E2EKEY --config=tenjin.test_url="http://127.0.0.1:$PORT/v0/purchase" \
    > "$WORK/$1.log" 2>&1) || status=$?
  grep "E2E" "$WORK/$1.log" || echo "E2E FAIL $1: no result (exit $status)"
  [ "$status" = 0 ]
}

start_mock
run send
stop_mock
run offline
start_mock
run resend
mode error
run unknown
mode ok
run resend_unknown
mode hang
run hang
mode ok
run resend_unknown
stop_mock
trap - EXIT

# The stand-in SDK got the calls in order: create, customer id, consent, connect, then the calls of the step
grep -o 'fake sdk: .*' "$WORK/send.log" | head -7 > "$WORK/send.calls"
cat > "$WORK/send.expected" <<'CALLS'
fake sdk: create app_store=googleplay cache_events=1
fake sdk: customer_user_id e2e-user
fake sdk: consent 1
fake sdk: connect
fake sdk: event example_open
fake sdk: event levelup 3
fake sdk: purchase gold_store USD 1 0.99 receipt=19 signature=4 transaction=
CALLS
diff -u "$WORK/send.expected" "$WORK/send.calls"
echo "linux: SDK calls in order"

# Every purchase reached the server as many times as the rules say, and every request is well formed
node -e '
const lines = require("fs").readFileSync(process.argv[1], "utf8").split("\n").filter(Boolean).map((l) => JSON.parse(l))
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
const expected = { gold_send_1: 1, gold_send_2: 1, gold_offline: 1, gold_unknown: 2, gold_hang: 2 }
for (const [id, n] of Object.entries(expected)) if (count[id] !== n) problems.push(id + " " + count[id] + " times, expected " + n)
if (Object.keys(count).length !== Object.keys(expected).length) problems.push("unexpected purchases " + Object.keys(count))
console.log(problems.length ? "FAIL " + problems.join("; ") : "linux: " + lines.length + " requests, each purchase as often as the rules say")
process.exit(problems.length ? 1 : 0)
' "$LOG"

echo "all tests passed"
