#!/bin/bash
set -xeuo pipefail

. $(dirname $0)/common.sh

# Reject truncating an interface name before attempting namespace entry.
if result=$(timeout 5 slirp4netns "$$" abcdefghijklmnop 2>&1); then
    exit 1
fi
grep -F "tapname is too long" <<<"$result"

unshare -r -n sleep infinity &
child=$!

wait_for_network_namespace $child

touch keep_alive

# Readable data alone is not a termination signal. Keep the write end
# open until the test explicitly removes keep_alive.
slirp4netns -e 10 -r 11 $child tap11 \
    10< <(printf x; while test -e keep_alive; do sleep 0.1; done) \
    11>configured &

slirp_pid=$!

function cleanup {
	set +xeuo pipefail
	kill -9 $child $slirp_pid
	rm -f keep_alive configured
}
trap cleanup EXIT

# Wait until the main loop is ready; the pipe is already readable.
wait_for_file_content 1 configured
sleep 0.2
kill -0 $slirp_pid

rm keep_alive

wait_process_exits $slirp_pid

if kill -0 $slirp_pid; then
	exit 1
fi
wait "$slirp_pid"

exit 0
