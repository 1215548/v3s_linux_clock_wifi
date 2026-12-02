#!/bin/bash
# Host test for dhcp_server v2 (unicast replies + static ARP).
# Runs the REAL host-built dhcp_server under the fake_net LD_PRELOAD shim,
# which feeds it synthetic DISCOVER/REQUEST packets (no real network I/O:
# this sandbox blocks UDP sendto) and records every sendto/ioctl/system.
# Proves, on the actual binary:
#   1. every reply goes UNICAST to yiaddr (192.168.10.20 / .21), never to
#      255.255.255.255, even when the client sets the broadcast flag;
#   2. a static ARP entry (SIOCSARP, ATF_COM) is installed for yiaddr ->
#      chaddr before each reply;
#   3. when the SIOCSARP ioctl fails, the server falls back to `arp -s`
#      and still replies unicast;
#   4. the server log (/tmp/dhcp.log) shows DISCOVER bcast=1, OFFER,
#      REQUEST, ACK and "reply via unicast ... (bcast flag ignored)".
# Exit 0 = all checks pass.
set -u
cd "$(dirname "$0")/.." || exit 1
FAIL=0
check() { if [ "$1" = 1 ]; then echo "PASS: $2"; else echo "FAIL: $2"; FAIL=1; fi; }
# make sure no stray server from an earlier run holds the test port
# (SIGKILL: these servers have no signal handler, and a plain SIGTERM
# did not reliably reap the ones orphaned by an earlier killed shell)
for p in /proc/[0-9]*; do
    if [ "$(cat $p/comm 2>/dev/null)" = "dhcp_server_host" ]; then kill -9 "$(basename "$p")" 2>/dev/null; fi
done
sleep 1

gcc -O2 -Wall -o /tmp/dhcp_server_host \
    ~/workspace/github/v3s_linux_clock_wifi/tools/dhcp_server/dhcp_server.c 2>/dev/null \
    || { echo "FAIL: host build of dhcp_server.c"; exit 1; }
gcc -O2 -shared -fPIC -o /tmp/fake_net.so test/fake_net.c -ldl \
    || { echo "FAIL: build of fake_net.so"; exit 1; }
python3 test/mk_fake_pkts.py >/dev/null

run_server() {  # $1 = extra env (e.g. FAKE_IOCTL_FAIL=1), $2 = tag
    rm -f /tmp/dhcp.log /tmp/dhcp.leases /tmp/fake_net.log
    env FAKE_PKTS=/tmp/fake_pkts.bin FAKE_LOG=/tmp/fake_net.log $1 \
        LD_PRELOAD=/tmp/fake_net.so timeout 4 /tmp/dhcp_server_host \
        -i lo --port 1067 --ip 192.168.10.1 \
        --pool-start 192.168.10.20 --pool-end 192.168.10.100 \
        --leases-file /tmp/dhcp.leases >/tmp/dhcp_stdout.log 2>&1
}

echo "--- run 1: SIOCSARP succeeds ---"
run_server "" "ok"
grep -q "SENDTO dst=192.168.10.20:68.*dhcp_type=2" /tmp/fake_net.log \
    && check 1 "OFFER goes unicast to 192.168.10.20:68 (not broadcast)" \
    || check 0 "OFFER goes unicast to 192.168.10.20:68 (not broadcast)"
grep -q "SENDTO dst=192.168.10.20:68.*dhcp_type=5" /tmp/fake_net.log \
    && check 1 "ACK goes unicast to 192.168.10.20:68" \
    || check 0 "ACK goes unicast to 192.168.10.20:68"
grep -q "SENDTO dst=192.168.10.21:68.*dhcp_type=2" /tmp/fake_net.log \
    && check 1 "2nd DISCOVER (no bcast flag) also answered unicast (.21)" \
    || check 0 "2nd DISCOVER (no bcast flag) also answered unicast (.21)"
! grep -q "SENDTO dst=255.255.255.255" /tmp/fake_net.log \
    && check 1 "no reply ever sent to broadcast 255.255.255.255" \
    || check 0 "no reply ever sent to broadcast 255.255.255.255"
grep -q "SIOCSARP ip=192.168.10.20 mac=42:21:f5:45:0e:d6 flags=0x2 dev=lo" /tmp/fake_net.log \
    && check 1 "static ARP installed for 192.168.10.20 -> phone MAC (ATF_COM)" \
    || check 0 "static ARP installed for 192.168.10.20 -> phone MAC (ATF_COM)"
[ "$(grep -c "^SIOCSARP" /tmp/fake_net.log)" = 3 ] \
    && check 1 "SIOCSARP runs before every reply (3 replies)" \
    || check 0 "SIOCSARP runs before every reply (3 replies, got $(grep -c '^SIOCSARP' /tmp/fake_net.log))"
! grep -q "^SYSTEM" /tmp/fake_net.log \
    && check 1 "no arp -s fallback needed when ioctl succeeds" \
    || check 0 "no arp -s fallback needed when ioctl succeeds"
grep -q "DISCOVER from 42:21:f5:45:0e:d6 bcast=1" /tmp/dhcp.log \
    && check 1 "server log: DISCOVER bcast=1 recorded" \
    || check 0 "server log: DISCOVER bcast=1 recorded"
grep -q "OFFER 192.168.10.20 to 42:21:f5:45:0e:d6" /tmp/dhcp.log \
    && check 1 "server log: OFFER recorded" \
    || check 0 "server log: OFFER recorded"
grep -q "REQUEST from 42:21:f5:45:0e:d6 for 192.168.10.20" /tmp/dhcp.log \
    && check 1 "server log: REQUEST recorded" \
    || check 0 "server log: REQUEST recorded"
grep -q "ACK 192.168.10.20 to 42:21:f5:45:0e:d6" /tmp/dhcp.log \
    && check 1 "server log: ACK recorded (handshake completes)" \
    || check 0 "server log: ACK recorded (handshake completes)"
grep -q "reply via unicast 192.168.10.20 (bcast flag ignored)" /tmp/dhcp.log \
    && check 1 "server log: unicast + bcast-flag-ignored noted" \
    || check 0 "server log: unicast + bcast-flag-ignored noted"
grep -q "dhcp_server: bind 0.0.0.0:1067 ok" /tmp/dhcp.log \
    && check 1 "server log: bind ok recorded" \
    || check 0 "server log: bind ok recorded"

echo "--- run 2: SIOCSARP fails -> arp -s fallback ---"
run_server "FAKE_IOCTL_FAIL=1" "fail"
grep -q "^SYSTEM arp -s 192.168.10.20 42:21:f5:45:0e:d6" /tmp/fake_net.log \
    && check 1 "ioctl failure falls back to arp -s with the right IP+MAC" \
    || check 0 "ioctl failure falls back to arp -s with the right IP+MAC"
grep -q "SENDTO dst=192.168.10.20:68.*dhcp_type=2" /tmp/fake_net.log \
    && check 1 "OFFER still unicast when the ioctl fails" \
    || check 0 "OFFER still unicast when the ioctl fails"
grep -q "static ARP: ioctl SIOCSARP failed" /tmp/dhcp.log \
    && check 1 "server log: ioctl failure is logged, not silent" \
    || check 0 "server log: ioctl failure is logged, not silent"

echo "--- run 3: bind failure is logged (port held WITHOUT SO_REUSEADDR) ---"
# NOTE: the server sets SO_REUSEADDR, so a second server instance binds
# fine -- the stale-holder case is a foreign socket, not a second server.
# Hold the port with a plain socket (no SO_REUSEADDR) so the bind must fail.
rm -f /tmp/dhcp.log
python3 -c "
import socket, time
s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
s.bind(('0.0.0.0', 1067))
time.sleep(6)
" &
HOLDER_PID=$!
sleep 0.5
if ! kill -0 $HOLDER_PID 2>/dev/null; then
    check 0 "bind-failure setup: holder could not bind port 1067 (stray server?)"
else
    timeout 3 /tmp/dhcp_server_host -i lo --port 1067 --ip 192.168.10.1 --leases-file /tmp/dhcp.leases >/tmp/dhcp_b.out 2>&1
    B_RC=$?
    [ "$B_RC" = 1 ] && grep -q "bind 0.0.0.0:1067 failed: Address already in use" /tmp/dhcp_b.out \
        && check 1 "server exits 1 and logs bind failed: Address already in use" \
        || check 0 "server exits 1 and logs bind failed: Address already in use"
    kill $HOLDER_PID 2>/dev/null; wait $HOLDER_PID 2>/dev/null
fi

echo
[ "$FAIL" = 0 ] && echo "DHCP SERVER TEST: all checks passed" || echo "DHCP SERVER TEST: FAILURES"
exit $FAIL
