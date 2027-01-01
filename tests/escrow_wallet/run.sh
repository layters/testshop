#!/usr/bin/env bash
# run.sh <monerod> <escrow_wallet_test> <scenario> <output directory>
# Starts a private regtest daemon for one scenario and stops it again.
set -euo pipefail
monerod=$1; test_program=$2; scenario=$3; out=$4
port=${PORT:-28081}
mkdir -p "$out"
"$monerod" --regtest --offline --fixed-difficulty 1 --non-interactive --no-igd --no-zmq \
    --data-dir "$out/chain" --rpc-bind-ip 127.0.0.1 --rpc-bind-port "$port" \
    --p2p-bind-ip 127.0.0.1 --p2p-bind-port $((port + 1)) --log-file "$out/monerod.log" > "$out/monerod.out" 2>&1 &
daemon=$!
trap 'kill "$daemon" 2>/dev/null || true; wait "$daemon" 2>/dev/null || true' EXIT
up=no
for _ in $(seq 60); do
    if curl -fs --noproxy '*' "http://127.0.0.1:$port/get_height" > /dev/null; then up=yes; break; fi
    kill -0 "$daemon" 2>/dev/null || break
    sleep 1
done
if [ "$up" != yes ]; then echo "monerod did not start"; tail -n 30 "$out/monerod.out"; exit 1; fi
status=0
timeout "${LIMIT:-1500}" "$test_program" "$scenario" "http://127.0.0.1:$port" "$out/wallets" 2>&1 | tee "$out/result.txt" || status=$?
[ "$status" != 124 ] || echo "RESULT $scenario TIMEOUT"
# Everything the program, neroshop's wallet code and the monero libraries printed is in
# result.txt. No seed, password, setup message or address may be in there.
if [ "$status" = 0 ]; then
    [ -s "$out/wallets/secrets.txt" ] || { echo "RESULT $scenario FAIL: no list of secrets"; exit 1; }
    if grep -qF -f "$out/wallets/secrets.txt" "$out/result.txt"; then echo "RESULT $scenario FAIL: a secret or an address was printed"; exit 1; fi
    echo "  ok: none of $(wc -l < "$out/wallets/secrets.txt") secrets and addresses was printed"
fi
exit "$status"
