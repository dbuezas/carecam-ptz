#!/bin/sh
# boot step of speaker-volume-works (apatch, ../shared/apatch). apollo may still be starting (UPX unpacks it
# first), so retry for about a minute:
#  1. patch savedvolume: apollo's own audio setup uses the saved volume (so prompts start at it); until
#     apollo has loaded it, the last run's volume (kept in /app/userdata/volume by the watcher)
#  2. the watcher: applies the saved volume when it changes (apollo stores a change but never applies it)
# Logs: /tmp/volume.log
cd /app/userdata
n=0
until ./apatch "$(pidof apollo)" apply savedvolume "$(cat volume 2>/dev/null)" >/tmp/volume.log 2>&1; do
	n=$((n + 1))
	[ $n -ge 60 ] && exit 1
	sleep 1
done
m=0
while [ $m -lt 60 ]; do
	./apatch "$(pidof apollo)" volume >>/tmp/volume.log 2>&1
	[ $? = 0 ] && exit 0 # apollo went away
	m=$((m + 1))
	sleep 1
done
