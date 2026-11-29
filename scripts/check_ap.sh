#!/bin/sh
# check_ap.sh - prove, on the board, whether V3s-Open is really open.
# Run: sh check_ap.sh
# It stops the old hostapd, starts a fresh one in debug mode for ~15 s,
# then prints what hostapd actually loaded. No WPA/RSN lines = open.
echo "== 1. config hostapd will read =="
cat /etc/hostapd.conf
echo ""
echo "== 2. stop old hostapd (phone should lose V3s-Open now) =="
killall hostapd 2>/dev/null
sleep 2
ps | grep hostapd | grep -v grep && echo "STILL RUNNING - kill it with: killall -9 hostapd" || echo "hostapd stopped"
echo ""
echo "== 3. start hostapd in debug mode, 15 s =="
hostapd -dd /etc/hostapd.conf > /tmp/hostapd.log 2>&1 &
HPID=$!
sleep 15
kill $HPID 2>/dev/null
wait $HPID 2>/dev/null
echo "== 4. what the log says about encryption =="
grep -i -E "wpa|rsn|privacy|WEP|AP-ENABLED|AP-DISABLED|Configuration file" /tmp/hostapd.log | head -30
echo ""
echo "(no WPA/RSN lines above = the AP is open; WPA/RSN lines = it is still encrypted)"
echo ""
echo "== 5. restart it normally =="
hostapd -B /etc/hostapd.conf
sleep 2
hostapd_cli status 2>/dev/null | head -20
iw dev wlan0 info 2>/dev/null
echo ""
echo "Done. Now on the phone: forget V3s-Open, toggle Wi-Fi off/on, rescan."
