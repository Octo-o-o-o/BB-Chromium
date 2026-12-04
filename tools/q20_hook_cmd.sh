#!/bin/sh
# Run on the Q20 with the browser proxy switched off.
set -eu
set -- /apps/com.octoooo.bb10browser.*/native
[ "$#" -eq 1 ] && [ -x "$1/bb10proxy" ] || exit 1
native=$1
export PYTHONHOME=/usr
export PYTHONPATH=/usr/lib/python32.zip:/usr/lib/python3.2/lib-dynload
umask 077
work=${TMPDIR:-/var/tmp}/bb10proxy-test.$$
mkdir "$work"
trace_pid=
cleanup() {
    if [ -n "$trace_pid" ]; then
        kill "$trace_pid" 2>/dev/null || true
        wait "$trace_pid" 2>/dev/null || true
    fi
    rm -f "$work/rules" "$work/trace"
    /usr/bin/python3.2 -c 'import os,sys; os.rmdir(sys.argv[1])' "$work"
}
trap cleanup EXIT
trap 'exit 1' HUP INT TERM
"$native/bb10proxy" --trace > "$work/trace" &
trace_pid=$!
sleep 1
grep -q '^READY$' "$work/trace"
probe() {
    { echo "MODE $1"; echo "MATCH,DIRECT"; } > "$work/rules"
    BB10_SOCKS=127.0.0.1:17890 BB10_PROXY_MODE="$1" BB10_PROXY_RULES="$work/rules" LD_PRELOAD="$native/lib/libproxyhook.so" /usr/bin/python3.2 -c 'import socket
try:
    socket.create_connection(("203.0.113.1", 80), 3).close()
except socket.error:
    pass'
}
probe rule
if grep -q '^CONNECT ' "$work/trace"; then exit 1; fi
probe global
grep -q '^CONNECT 203.0.113.1 80$' "$work/trace"
echo HOOK_TEST_OK
