#!/bin/sh
# /app/userdata/boot.sh: started at boot by /app/abin/app_post.sh (flashed once, see README.md), after
# apollo starts. Runs every add-on's boot step, /app/userdata/boot.d/<add-on>.sh, each in the background.
# To turn one add-on off: delete its file in boot.d and reboot.
for f in /app/userdata/boot.d/*.sh; do
	[ -x "$f" ] && "$f" >/dev/null 2>&1 &
done
