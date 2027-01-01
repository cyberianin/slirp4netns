#!/bin/bash
set -xeuo pipefail

. "$(dirname "$0")/common.sh"

# A root or root-group mapping would not exercise the unmapped-ID case.
if [ "$(id -u)" -eq 0 ] || [ "$(id -g)" -eq 0 ]; then
	exit "$TEST_EXIT_CODE_SKIP"
fi

# Keep all sandbox mounts inside a private outer mount namespace, including
# when this test is run against a baseline without recursive isolation.
if [ "${1:-}" != isolated ]; then
	exec unshare --user --map-current-user --mount --propagation private -- "$0" isolated
fi

workdir=$(mktemp -d)
child=
slirp_pid=
function cleanup {
	if [ -n "$slirp_pid" ]; then
		kill "$slirp_pid" 2>/dev/null || true
		wait "$slirp_pid" 2>/dev/null || true
	fi
	if [ -n "$child" ]; then
		kill "$child" 2>/dev/null || true
		wait "$child" 2>/dev/null || true
	fi
	rm -rf -- "$workdir"
}
trap cleanup EXIT

unshare --user --map-current-user --net sleep infinity &
child=$!

# Do not race the unshare child before it has entered both new namespaces.
for i in $(seq 1 40); do
	if [ "$(readlink "/proc/$child/ns/user" || true)" != "$(readlink /proc/self/ns/user)" ] &&
		[ "$(readlink "/proc/$child/ns/net" || true)" != "$(readlink /proc/self/ns/net)" ]; then
		break
	fi
	sleep 0.5
done
test -n "$(readlink "/proc/$child/ns/user")"
test -n "$(readlink "/proc/$child/ns/net")"
test "$(readlink "/proc/$child/ns/user")" != "$(readlink /proc/self/ns/user)"
test "$(readlink "/proc/$child/ns/net")" != "$(readlink /proc/self/ns/net)"
wait_for_network_namespace "$child"

# Prove this is the intended fixture, not the usual root mapping.
awk -v uid="$(id -u)" '$1 == uid && $3 == 1 {mapped=1} $1 == 0 {root=1} END {exit !(mapped && !root)}' "/proc/$child/uid_map"
awk -v gid="$(id -g)" '$1 == gid && $3 == 1 {mapped=1} $1 == 0 {root=1} END {exit !(mapped && !root)}' "/proc/$child/gid_map"

slirp4netns --ready-fd=3 --enable-sandbox "$child" tap11 3>"$workdir/ready" &
slirp_pid=$!
wait_for_file_content 1 "$workdir/ready"
kill -0 "$slirp_pid"

# The same mandatory sandbox still drops all other capabilities.
awk '
	$1 == "CapEff:" {eff=($2 == "0000000000000400")}
	$1 == "CapPrm:" {prm=($2 == "0000000000000400")}
	$1 == "CapInh:" {inh=($2 == "0000000000000400")}
	$1 == "CapAmb:" {amb=($2 == "0000000000000000")}
	$1 == "NoNewPrivs:" {nnp=($2 == 1)}
	END {exit !(eff && prm && inh && amb && nnp)}
' "/proc/$slirp_pid/status"
test -e "/proc/$slirp_pid/root/etc"
test -e "/proc/$slirp_pid/root/run"
test ! -e "/proc/$slirp_pid/root/old"
nsenter $(nsenter_flags "$child") ip link show tap11
