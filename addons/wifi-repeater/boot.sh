#!/bin/sh
# boot step of wifi-repeater: repeaterd (the same script as on my XM cameras, README.md) with this camera's paths.
# It runs for good and reads /app/userdata/repeater.conf every 5 s; the access point is on while that file has an
# ssid and a pass and no enabled=0. Log: /var/run/repeater/log
export PATH="$PATH:/app/bin"                       # hostapd
export REPEATER_CONF=/app/userdata/repeater.conf
export REPEATER_BIN=/app/userdata                  # mdnsrelay, dhcpfwd, wifictl
export REPEATER_AP=wlan1                           # the radio's spare interface (wlan0 is the link to the router)
exec sh /app/userdata/repeaterd
