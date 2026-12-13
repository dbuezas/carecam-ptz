#!/bin/sh
# boot step of lights-only-when-watched: lightsd (README.md) with this camera's config file. It runs for good and
# reads the file every second. Log of the pins that change: /var/run/lightsd.log
exec /app/userdata/lightsd /app/userdata/lights-only-when-watched.conf
