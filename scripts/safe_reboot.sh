#!/bin/sh
# safe_reboot.sh - V3s: stop AP/WiFi cleanly, then reboot (avoids MMC1 data-error loop)
# Usage: sh safe_reboot.sh
killall hostapd wpa_supplicant dhcp_server wallpaper_server 2>/dev/null
sleep 1
ip link set wlan0 down 2>/dev/null
rmmod r8723bs 2>/dev/null
rmmod cfg80211 2>/dev/null
sync
reboot
