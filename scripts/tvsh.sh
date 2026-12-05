#!/bin/sh
# tvsh - open a root shell on the TV (re-arms automatically if needed)
/tmp/tvarm.sh || exit 1
exec nc <TV_IP> 2327

