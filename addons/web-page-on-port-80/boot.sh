#!/bin/sh
# boot step of web-page-on-port-80: the web page and its bridge (carecam_ws) on port 80. Log: /tmp/cw.log
cd /app/userdata && exec ./carecam_ws 80 index.html >/tmp/cw.log 2>&1
