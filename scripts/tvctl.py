#!/usr/bin/env python3
"""tvctl - control a Hisense Vidaa TV over MQTT (paired client)."""
import hashlib, json, os, ssl, sys, time
import paho.mqtt.client as mqtt

PATTERN = "38D65DC30F45109A369A86FCE866A85B"
XOR = 0x569814772b03a968
HOST, PORT = "<TV_IP>", 36669
UUID_FILE = "/etc/vidaa/uuid"
TOKEN_FILE = "/etc/vidaa/token.json"
CERT, KEY = "/etc/vidaa/c.pem", "/etc/vidaa/c.key"

APPS = {
    "netflix": {"name": "Netflix", "urlType": 37, "storeType": 0, "url": "netflix"},
    "youtube": {"name": "YouTube", "urlType": 37, "storeType": 0, "url": "youtube"},
    "prime": {"name": "Prime Video", "urlType": 37, "storeType": 0, "url": "amazon"},
    "disney": {"name": "Disney+", "urlType": 37, "storeType": 0, "url": "disneyplus"},
    "plex": {"name": "Plex", "urlType": 37, "storeType": 0, "url": "plex"},
}
SOURCES = {"tv": "0", "av": "1", "component": "2", "hdmi1": "3", "hdmi2": "4", "hdmi3": "5", "hdmi4": "6"}

def md5(s):
    return hashlib.md5(s.encode()).hexdigest().upper()

def ids():
    u = open(UUID_FILE).read().strip()
    return u, f"{u}$his${md5(f'{PATTERN}${u}')[:6]}_vidaacommon_001"

def load_tokens():
    with open(TOKEN_FILE) as f:
        return json.load(f)

def save_tokens(t):
    with open(TOKEN_FILE, "w") as f:
        json.dump(t, f, indent=2)
    os.chmod(TOKEN_FILE, 0o600)

def connect(password, cid, out):
    ctx = ssl.create_default_context()
    ctx.check_hostname = False
    ctx.verify_mode = ssl.CERT_NONE
    ctx.load_cert_chain(CERT, KEY)
    c = mqtt.Client(client_id=cid, clean_session=True, protocol=mqtt.MQTTv311)
    c.username_pw_set(f"his${int(time.time()) ^ XOR}", password)
    c.tls_set_context(ctx)
    state = {"rc": None}

    def on_connect(cl, ud, flags, rc):
        state["rc"] = rc

    c.on_connect = on_connect
    c.on_message = lambda cl, ud, m: out.append((time.time(), m.topic, m.payload.decode("utf-8", "replace")))
    c.connect(HOST, PORT, keepalive=60)
    c.loop_start()
    for _ in range(100):
        if state["rc"] is not None:
            break
        time.sleep(0.1)
    return c, state["rc"]

def subscribe(c, cid):
    for t in [
        f"/remoteapp/mobile/{cid}/ui_service/data/state",
        f"/remoteapp/mobile/{cid}/ui_service/data/sourcelist",
        f"/remoteapp/mobile/{cid}/ui_service/data/applist",
        f"/remoteapp/mobile/{cid}/platform_service/data/volume",
        f"/remoteapp/mobile/{cid}/platform_service/data/tokenissuance",
        f"/remoteapp/mobile/{cid}/platform_service/data/gettvinfo",
        f"/remoteapp/mobile/{cid}/platform_service/data/getdeviceinfo",
        "/remoteapp/mobile/broadcast/ui_service/state",
        "/remoteapp/mobile/broadcast/platform_service/actions/volumechange",
    ]:
        c.subscribe(t)

def wait_msg(out, needle=None, timeout=6.0, since=0.0):
    end = time.time() + timeout
    while time.time() < end:
        for ts, topic, payload in out:
            if ts <= since:
                continue
            if needle is None or needle in topic:
                return topic, payload
        time.sleep(0.1)
    return None, None

def main():
    if len(sys.argv) < 2:
        print("usage: tvctl key KEY_HOME | vol | volup | voldown | mute | power | state | sources | apps | source hdmi1 | app netflix | raw TOPIC PAYLOAD")
        return 2
    cmd = sys.argv[1]
    u, cid = ids()
    tok = load_tokens()
    out = []

    c, rc = connect(tok["access_token"], cid, out)
    if rc != 0:
        print(f"access token rejected (rc={rc}), refreshing with refresh token...")
        c.loop_stop(); c.disconnect()
        out = []
        c, rc = connect(tok["refresh_token"], cid, out)
        if rc != 0:
            print(f"refresh token rejected too (rc={rc}). re-pair needed.")
            return 1
        subscribe(c, cid)
        c.subscribe(f"/remoteapp/mobile/{cid}/platform_service/data/tokenissuance")
        since = time.time()
        c.publish(f"/remoteapp/tv/platform_service/{cid}/data/gettoken", "")
        topic, payload = wait_msg(out, "tokenissuance", 8.0, since)
        if not payload:
            print("no new token issued")
            return 1
        try:
            data = json.loads(payload)
            tok["access_token"] = data["accesstoken"]
            tok["refresh_token"] = data["refreshtoken"]
            tok["access_token_time"] = int(data.get("accesstoken_time", time.time()))
            tok["refresh_token_time"] = int(data.get("refreshtoken_time", time.time()))
            tok["access_token_days"] = data.get("accesstoken_duration_day", 2)
            tok["refresh_token_days"] = data.get("refreshtoken_duration_day", 30)
            save_tokens(tok)
            print("tokens refreshed and saved")
        except Exception as e:
            print("could not parse token response:", e)
            return 1

    subscribe(c, cid)
    time.sleep(0.3)
    since = time.time()

    if cmd == "key":
        c.publish(f"/remoteapp/tv/remote_service/{cid}/actions/sendkey", sys.argv[2])
        print("sent", sys.argv[2])
    elif cmd == "volup":
        c.publish(f"/remoteapp/tv/remote_service/{cid}/actions/sendkey", "KEY_VOLUMEUP"); print("sent KEY_VOLUMEUP")
    elif cmd == "voldown":
        c.publish(f"/remoteapp/tv/remote_service/{cid}/actions/sendkey", "KEY_VOLUMEDOWN"); print("sent KEY_VOLUMEDOWN")
    elif cmd == "mute":
        c.publish(f"/remoteapp/tv/remote_service/{cid}/actions/sendkey", "KEY_MUTE"); print("sent KEY_MUTE")
    elif cmd == "power":
        c.publish(f"/remoteapp/tv/remote_service/{cid}/actions/sendkey", "KEY_POWER"); print("sent KEY_POWER")
    elif cmd == "vol":
        c.publish(f"/remoteapp/tv/platform_service/{cid}/actions/getvolume", "")
        t, p = wait_msg(out, "volume", 6.0, since)
        print(p.strip() if p else "no volume response")
    elif cmd == "state":
        c.publish(f"/remoteapp/tv/ui_service/{cid}/actions/gettvstate", "")
        t, p = wait_msg(out, "state", 6.0, since)
        print(p.strip() if p else "no state response")
    elif cmd == "sources":
        c.publish(f"/remoteapp/tv/ui_service/{cid}/actions/sourcelist", "")
        t, p = wait_msg(out, "sourcelist", 6.0, since)
        print(p.strip() if p else "no source list response")
    elif cmd == "apps":
        c.publish(f"/remoteapp/tv/ui_service/{cid}/actions/applist", "")
        t, p = wait_msg(out, "applist", 6.0, since)
        print(p.strip() if p else "no app list response")
    elif cmd == "source":
        sid = SOURCES.get(sys.argv[2].lower(), sys.argv[2])
        c.publish(f"/remoteapp/tv/ui_service/{cid}/actions/changesource", json.dumps({"sourceid": sid}))
        print("switched to source", sid)
    elif cmd == "app":
        app = APPS.get(sys.argv[2].lower())
        if not app:
            app = {"name": sys.argv[2], "urlType": 37, "storeType": 0, "url": sys.argv[2]}
        c.publish(f"/remoteapp/tv/ui_service/{cid}/actions/launchapp", json.dumps(app))
        print("launching", app["name"])
    elif cmd == "info":
        c.publish(f"/remoteapp/tv/platform_service/{cid}/actions/gettvinfo", "")
        c.publish(f"/remoteapp/tv/platform_service/{cid}/actions/getdeviceinfo", "")
        print("requested tv + device info")
    elif cmd == "raw":
        c.publish(sys.argv[2], sys.argv[3] if len(sys.argv) > 3 else "")
        print("raw published")
    else:
        print("unknown command", cmd)
        c.loop_stop(); c.disconnect()
        return 2

    time.sleep(1.5)
    for ts, topic, payload in out:
        if ts > since:
            print("EVENT", topic, "=>", payload.strip()[:1200].replace("\n", " "))
    c.loop_stop()
    c.disconnect()
    return 0

if __name__ == "__main__":
    sys.exit(main())
