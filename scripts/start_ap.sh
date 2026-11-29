#!/bin/sh
# start_ap.sh - V3s + RTL8723BS: one command to start AP + DHCP + wallpaper server
# Usage: sh start_ap.sh   (or: ./start_ap.sh)
# Needs: /usr/sbin/hostapd + /etc/hostapd.conf, /usr/sbin/dhcp_server,
#        /usr/bin/wallpaper_server + /www/index.html, /ko_path/*.ko
killall wpa_supplicant 2>/dev/null
rm -f /var/run/wpa_supplicant/wlan0
sleep 1
if ! ip link show wlan0 >/dev/null 2>&1; then
  [ -f /ko_path/cfg80211.ko ] && insmod /ko_path/cfg80211.ko 2>/dev/null
  insmod /ko_path/r8723bs.ko
  sleep 2
fi
ip link set wlan0 up
ip addr flush dev wlan0 2>/dev/null
ip addr add 192.168.10.1/24 dev wlan0
hostapd -B /etc/hostapd.conf
sleep 2
dhcp_server &
sleep 1
mkdir -p /data /www
cd /www && wallpaper_server &
sleep 1
echo "AP done. Phone: join V3s-AP, open http://192.168.10.1:8080"
ip addr show wlan0 | grep "inet "
ps | grep -E "hostapd|dhcp_server|wallpaper_server" | grep -v grep
