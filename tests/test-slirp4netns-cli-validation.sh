#!/bin/bash
set -xeuo pipefail

expect_rejected() {
    local diagnostic=$1 output
    shift
    if output=$(timeout 5 slirp4netns "$@" 2>&1); then
        printf 'unexpected successful CLI invocation: %s\n' "$*"
        exit 1
    fi
    grep -F -- "$diagnostic" <<<"$output"
}

# Options are parsed before --help; these checks need no network namespace.
for invalid in "" -1 2147483648 4294967296 4294967297 999999999999999999999999; do
    expect_rejected "exit-fd must be a non-negative integer" -e "$invalid" --help
    expect_rejected "ready-fd must be a non-negative integer" -r "$invalid" --help
done
for invalid in "" 0 -1 65522 4294968796 999999999999999999999999; do
    expect_rejected "MTU must be a positive integer" -m "$invalid" --help
done
slirp4netns -e 0 -r 2147483647 -m 1 --help >/dev/null
slirp4netns -e 2147483647 -r 0 -m 65521 --help >/dev/null
expect_rejected "PID must be a positive integer" 6442450942 tap-test
for invalid in "" -1 2147483648 4294967296; do
    expect_rejected "TAPFD must be a file descriptor" -e 2147483646 --netns-type=tapfd -- "$invalid"
done

# Invalid MACs must fail before any TAP or namespace setup.
for invalid in aa:bb:cc:dd:ee aa:bb:cc:dd:ee:ffjunk a:bb:cc:dd:ee:ff \
    aaa:bb:cc:dd:ee:ff aa-bb-cc-dd-ee-ff aa:bb:cc:dd:ee:gg \
    aa:bb:cc:dd:ee:ff: "aa:bb:cc:dd:ee: f"; do
    expect_rejected "invalid MAC address" -c --macaddress="$invalid" -e 2147483646 --netns-type=tapfd 2147483647
done

# A closed exit pipe and inert FIFO in place of TAP need no namespace.
# This exercises the configuration path, including the /1 mask under UBSan.
tap_fixture=$(mktemp -d)
trap 'rm -f -- "$tap_fixture/tap"; rmdir -- "$tap_fixture"' EXIT
mkfifo "$tap_fixture/tap"
exec 4<>"$tap_fixture/tap"
output=$(timeout 5 slirp4netns -c --disable-host-loopback --cidr=128.0.0.0/1 \
    --macaddress=AA:bb:CC:dd:EE:ff --netns-type=tapfd -e 3 4 3< <(:))
grep -F "* Netmask:         128.0.0.0" <<<"$output"
grep -F "* MAC address:     aa:bb:cc:dd:ee:ff" <<<"$output"

version=$(slirp4netns -v | sed -n 's/^SLIRP_CONFIG_VERSION_MAX: //p')
if [[ "${version:-0}" -ge 2 && -r /proc/net/if_inet6 ]] &&
    grep -Eq '[[:space:]]lo$' /proc/net/if_inet6; then
    output=$(timeout 5 slirp4netns --disable-host-loopback --enable-ipv6 \
        --outbound-addr6=lo --netns-type=tapfd -e 3 4 3< <(:))
    grep -F "* Outbound IPv6:    ::1" <<<"$output"
fi

exec 4>&-
