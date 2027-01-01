#!/bin/bash
set -xeuo pipefail

. "$(dirname "$0")/common.sh"
command -v python3 >/dev/null || exit "$TEST_EXIT_CODE_SKIP"

child=
slirp_pid=
cleanup() {
    if [[ -n "$slirp_pid" ]]; then
        kill "$slirp_pid" 2>/dev/null || true
        wait "$slirp_pid" || true
    fi
    if [[ -n "$child" ]]; then
        kill "$child" 2>/dev/null || true
        wait "$child" || true
    fi
}
trap cleanup EXIT

unshare -r -n sleep infinity &
child=$!
wait_for_network_namespace "$child"
slirp4netns -c "$child" tap11 &
slirp_pid=$!
wait_for_network_device "$child" tap11
read -r -a flags <<< "$(nsenter_flags "$child")"

# All destinations are owned local loopback listeners. The sender has both
# a fixed packet cap and a wall-clock deadline, and only the single namespace
# created above is entered. No public traffic or unbounded load.
python3 - "${flags[@]}" <<'PY'
import socket
import subprocess
import sys
import threading
import time

stop = threading.Event()
udp_received = 0

def read_exact(sock, size):
    data = b""
    while len(data) < size:
        chunk = sock.recv(size - len(data))
        if not chunk:
            break
        data += chunk
    return data

with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as udp, \
     socket.socket(socket.AF_INET, socket.SOCK_STREAM) as tcp:
    udp.bind(("127.0.0.1", 0))
    tcp.bind(("127.0.0.1", 0))
    tcp.listen(2)
    udp.settimeout(0.2)
    tcp.settimeout(0.2)
    udp_port = udp.getsockname()[1]
    tcp_port = tcp.getsockname()[1]

    def drain_udp():
        global udp_received
        while not stop.is_set():
            try:
                udp.recv(256)
                udp_received += 1
            except socket.timeout:
                pass

    def serve_tcp():
        while not stop.is_set():
            try:
                conn, _ = tcp.accept()
            except socket.timeout:
                continue
            with conn:
                conn.settimeout(1.5)
                if read_exact(conn, 4) == b"ping":
                    conn.sendall(b"pong")

    threads = [threading.Thread(target=drain_udp),
               threading.Thread(target=serve_tcp)]
    for thread in threads:
        thread.start()

    guest = r"""
import socket
import sys
import threading
import time

tcp_port, udp_port = map(int, sys.argv[1:])
def probe():
    with socket.create_connection(("10.0.2.2", tcp_port), timeout=1.5) as conn:
        conn.sendall(b"ping")
        data = b""
        while len(data) < 4:
            chunk = conn.recv(4 - len(data))
            if not chunk:
                break
            data += chunk
        assert data == b"pong", "host TCP reply incomplete"

probe()  # Confirm the local TCP path before the concurrent test.
started = threading.Event()
finished = threading.Event()
stop = threading.Event()
sent = 0

def send_local():
    global sent
    end = time.monotonic() + 3.0
    try:
        with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as sender:
            sender.settimeout(0.1)
            while sent < 250000 and time.monotonic() < end and not stop.is_set():
                try:
                    sender.sendto(b"x" * 64, ("10.0.2.2", udp_port))
                except socket.timeout:
                    continue
                sent += 1
                if sent >= 100:
                    started.set()
    finally:
        finished.set()

sender = threading.Thread(target=send_local)
sender.start()
try:
    assert started.wait(1.0), "bounded local sender did not start"
    before = sent
    assert not finished.is_set(), "local traffic ended before TCP probe"
    start = time.monotonic()
    probe()
    elapsed = time.monotonic() - start
    assert not finished.is_set(), "TCP deferred until local traffic stopped"
    assert elapsed < 1.5, "host TCP probe exceeded deadline"
    # Prove continued traffic after the probe; do not rely on a very short
    # successful roundtrip necessarily crossing a Python thread timeslice.
    progress_deadline = time.monotonic() + 0.1
    while sent <= before and not finished.is_set() and time.monotonic() < progress_deadline:
        time.sleep(0.001)
    assert sent > before and not finished.is_set(), "no concurrent local traffic"
    print("host TCP reply while guest sender active:", elapsed)
finally:
    stop.set()
    sender.join(timeout=4.0)
    assert not sender.is_alive()
"""
    try:
        subprocess.run(["nsenter", *sys.argv[1:], "python3", "-c", guest,
                        str(tcp_port), str(udp_port)], check=True, timeout=10)
        assert udp_received > 0, "host did not receive any local UDP traffic"
    finally:
        stop.set()
        for thread in threads:
            thread.join(timeout=2.0)
            assert not thread.is_alive()
PY
