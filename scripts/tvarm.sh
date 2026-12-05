#!/bin/sh
# tvarm - make sure the TV root shell is up, re-arming via MQTT + browser if needed
TV=<TV_IP>
PORT=2327
CID='<TV_UUID>$his$<RACE_MD5>_vidaacommon_001'

if nc -z -w2 $TV $PORT 2>/dev/null; then
  echo "root shell already up on $TV:$PORT"
  exit 0
fi

TOPIC="/remoteapp/tv/ui_service/$CID/actions/launchapp"
PAYLOAD="{\"name\":\"TV Browser\",\"urlType\":37,\"storeType\":100,\"url\":\"http://<PHONE_AP_IP>:8765/explorer2.html\"}"
echo 1234 | sudo -S tvctl raw "$TOPIC" "$PAYLOAD" 2>&1 | grep -v '\[sudo\]'

i=0
while [ $i -lt 20 ]; do
  sleep 2
  if nc -z -w2 $TV $PORT 2>/dev/null; then
    echo "root shell armed on $TV:$PORT"
    exit 0
  fi
  i=$((i+1))
done
echo "timeout waiting for $TV:$PORT"
exit 1

