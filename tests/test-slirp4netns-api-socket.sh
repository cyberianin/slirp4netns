#!/bin/bash
set -xeuo pipefail

. $(dirname $0)/common.sh

unshare -r -n sleep infinity &
child=$!

wait_for_network_namespace $child

tmpdir=$(mktemp -d /tmp/slirp4netns-bench.XXXXXXXXXX)
apisocket=${tmpdir}/slirp4netns.sock
apisocketlongpath=${tmpdir}/slirp4netns-TOO-LONG-AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA.sock

if slirp4netns -c $child --api-socket $apisocketlongpath tap11; then
	echo "expected failure with apisocket path too long" >&2
	kill -9 $child
	rm -rf $tmpdir
	exit 1
fi

slirp4netns -c $child --api-socket $apisocket tap11 &
slirp_pid=$!

wait_for_network_device $child tap11

function cleanup() {
	kill -9 $child $slirp_pid
	rm -rf $tmpdir
}
trap cleanup EXIT

result=$(echo 'badjson' | ncat -U $apisocket)
echo $result | jq .error.desc | grep "bad request: cannot parse JSON"

result=$(echo '{"unexpectedjson": 42}' | ncat -U $apisocket)
echo $result | jq .error.desc | grep "bad request: no execute found"

result=$(echo '{"execute": "bad"}' | ncat -U $apisocket)
echo $result | jq .error.desc | grep "bad request: unknown execute"

result=$(echo '{"execute": "add_hostfwd", "arguments":{"proto": "bad"}}' | ncat -U $apisocket)
echo $result | jq .error.desc | grep "bad request: add_hostfwd: bad arguments.proto"

# Invalid inputs must return an error without adding a forwarding entry.
for arguments in '{"host_port":8080,"guest_port":80}' \
                 '{"proto":null,"host_port":8080,"guest_port":80}' \
                 '{"proto":1,"host_port":8080,"guest_port":80}' \
                 '{"proto":true,"host_port":8080,"guest_port":80}' \
                 '{"proto":{},"host_port":8080,"guest_port":80}'; do
    result=$(printf '{"execute":"add_hostfwd","arguments":%s}\n' "$arguments" | ncat -U "$apisocket")
    printf '%s\n' "$result" | jq -e '.error.desc == "bad request: add_hostfwd: bad arguments.proto"'
done

for field in host_port guest_port; do
    for value in 0 -1 65536 70000 1.5 65535.5 1e300 null '"8080"' true '{}'; do
        if [[ $field == host_port ]]; then
            arguments="{\"proto\":\"tcp\",\"host_port\":$value,\"guest_port\":80}"
        else
            arguments="{\"proto\":\"tcp\",\"host_port\":8080,\"guest_port\":$value}"
        fi
        result=$(printf '{"execute":"add_hostfwd","arguments":%s}\n' "$arguments" | ncat -U "$apisocket")
        printf '%s\n' "$result" | jq -e --arg field "$field" '.error.desc == ("bad request: add_hostfwd: bad arguments." + $field)'
    done
done
# Missing numeric members are rejected too.
for field in host_port guest_port; do
    if [[ $field == host_port ]]; then
        arguments='{"proto":"tcp","guest_port":80}'
    else
        arguments='{"proto":"tcp","host_port":8080}'
    fi
    result=$(printf '{"execute":"add_hostfwd","arguments":%s}\n' "$arguments" | ncat -U "$apisocket")
    printf '%s\n' "$result" | jq -e --arg field "$field" '.error.desc == ("bad request: add_hostfwd: bad arguments." + $field)'
done
result=$(echo '{"execute":"list_hostfwd"}' | ncat -U "$apisocket")
printf '%s\n' "$result" | jq -e '(.return.entries // .entries) == []'

set +e
result=$(cat /dev/zero | ncat -U $apisocket || true)
set set -e
echo $result | jq .error.desc | grep "bad request: too large message"

result=$(echo '{"execute": "add_hostfwd", "arguments":{"proto": "tcp","host_port":8080,"guest_port":80}}' | ncat -U $apisocket)
[[ $(echo $result | jq .error) == null ]] || exit 1
id=$(echo $result | jq .return.id)
[[ $id == 1 ]] || exit 1

result=$(echo '{"execute": "list_hostfwd"}' | ncat -U $apisocket)
[[ $(echo $result | jq .error) == null ]]
[[ $(echo $result | jq .return.entries[0].id) == $id ]]
[[ $(echo $result | jq .return.entries[0].proto) == '"tcp"' ]]
[[ $(echo $result | jq .return.entries[0].host_addr) == '"0.0.0.0"' ]]
[[ $(echo $result | jq .return.entries[0].host_port) == 8080 ]]
[[ $(echo $result | jq .return.entries[0].guest_addr) == '"10.0.2.100"' ]]
[[ $(echo $result | jq .return.entries[0].guest_port) == 80 ]]

result=$(echo '{"execute": "remove_hostfwd", "arguments":{"id": 1}}' | ncat -U $apisocket)
[[ $(echo $result | jq .error) == null ]]

# see also: benchmarks/benchmark-iperf3-reverse.sh
