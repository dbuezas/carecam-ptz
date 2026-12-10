#!/bin/sh
# boot step of onvif-zoom-switches-lens: patch the running apollo in RAM (apatch, ../shared/apatch).
# apollo may still be starting (UPX unpacks it first), so retry for about a minute. Log: /tmp/zoomlens.log
cd /app/userdata
n=0
until ./apatch "$(pidof apollo)" apply zoomlens >/tmp/zoomlens.log 2>&1; do
	n=$((n + 1))
	[ $n -ge 30 ] && exit 1
	sleep 2
done
