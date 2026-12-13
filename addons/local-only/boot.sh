#!/bin/sh
# boot step of local-only: localonlyd (README.md) with this camera's config file. It runs for good and reads the file
# every 2 s. The file starts as "enabled=0", so the switch is off by default: localonlyd, the web app and Home
# Assistant all read a missing "enabled" (or a missing file) as on. Log of the changes: /var/run/local-only.log
CONF=/app/userdata/local-only.conf
[ -e $CONF ] || echo enabled=0 > $CONF
exec /app/userdata/localonlyd $CONF
