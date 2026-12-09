#!/usr/bin/env python3
"""tvctl - control a Hisense VIDAA TV over MQTT (paired client)."""
import hashlib
import json
import os
import ssl
import sys
import time

PATTERN = "38D65DC30F45109A369A86FCE866A85B"
XOR = 0x569814772B03A968
DEFAULT_PORT = 36669
DEFAULT_CONFIG_DIR = os.environ.get("VIDAA_CONFIG_DIR", "/etc/vidaa")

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


def ids(uuid_file):
    with open(uuid_file) as f:
        u = f.read().strip()
    return u, f"{u}$his${md5(f'{PATTERN}${u}')[:6]}_vidaacommon_001"


def load_tokens(token_file):
    with open(token_file) as f:
        return json.load(f)


def save_tokens(token_file, t):
    with open(token_file, "w") as f:
        json.dump(t, f, indent=2)
    os.chmod(token_file, 0o600)


def make_mqtt_client(mqtt_mod, client_id):
    if hasattr(mqtt_mod, "CallbackAPIVersion"):
        return mqtt_mod.Client(
            mqtt_mod.CallbackAPIVersion.VERSION1,
            client_id=client_id,
            clean_session=True,
            protocol=mqtt_mod.MQTTv311,
        )
    return mqtt_mod.Client(
        client_id=client_id,
        clean_session=True,
        protocol=mqtt_mod.MQTTv311,
    )


def connect(host, port, cert_file, key_file, password, cid, out):
    import paho.mqtt.client as mqtt

    ctx = ssl.create_default_context()
    ctx.check_hostname = False
    ctx.verify_mode = ssl.CERT_NONE
    ctx.load_cert_chain(cert_file, key_file)
    c = make_mqtt_client(mqtt, cid)
    c.username_pw_set(f"his${int(time.time()) ^ XOR}", password)
    c.tls_set_context(ctx)
    state = {"rc": None}

    def on_connect(cl, ud, flags, rc):
        state["rc"] = rc

    c.on_connect = on_connect
    c.on_message = lambda cl, ud, m: out.append((time.time(), m.topic, m.payload.decode("utf-8", "replace")))
    c.connect(host, port, keepalive=60)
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


def usage():
    print(
        "usage: tvctl [--host IP] [--port PORT] [--config-dir DIR] "
        "key KEY_HOME | vol | volup | voldown | mute | power | state | "
        "sources | apps | info | cid | source hdmi1 | app netflix | raw TOPIC [PAYLOAD]"
    )


def main(argv=None):
    args = list(sys.argv[1:] if argv is None else argv)
    host = os.environ.get("VIDAA_TV_IP", "")
    port = int(os.environ.get("VIDAA_TV_PORT", DEFAULT_PORT))
    config_dir = DEFAULT_CONFIG_DIR

    while args and args[0].startswith("--"):
        opt = args.pop(0)
        if opt in ("-h", "--help"):
            usage()
            return 0
        if opt == "--host" and args:
            host = args.pop(0)
        elif opt == "--port" and args:
            port = int(args.pop(0))
        elif opt == "--config-dir" and args:
            config_dir = args.pop(0)
        else:
            usage()
            return 2

    if not args:
        usage()
        return 2

    cmd = args[0]
    uuid_file = os.path.join(config_dir, "uuid")
    token_file = os.path.join(config_dir, "token.json")
    cert_file = os.path.join(config_dir, "c.pem")
    key_file = os.path.join(config_dir, "c.key")

    u, cid = ids(uuid_file)
    if cmd == "cid":
        print(cid)
        return 0

    if not host or host == "<TV_IP>":
        print("error: TV IP required via --host or VIDAA_TV_IP environment variable", file=sys.stderr)
        return 2

    tok = load_tokens(token_file)
    out = []

    c, rc = connect(host, port, cert_file, key_file, tok["access_token"], cid, out)
    if rc != 0:
        print(f"access token rejected (rc={rc}), refreshing with refresh token...")
        c.loop_stop()
        c.disconnect()
        out = []
        c, rc = connect(host, port, cert_file, key_file, tok["refresh_token"], cid, out)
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
            c.loop_stop()
            c.disconnect()
            return 1
        try:
            data = json.loads(payload)
            tok["access_token"] = data["accesstoken"]
            tok["refresh_token"] = data["refreshtoken"]
            tok["access_token_time"] = int(data.get("accesstoken_time", time.time()))
            tok["refresh_token_time"] = int(data.get("refreshtoken_time", time.time()))
            tok["access_token_days"] = data.get("accesstoken_duration_day", 2)
            tok["refresh_token_days"] = data.get("refreshtoken_duration_day", 30)
            save_tokens(token_file, tok)
            print("tokens refreshed and saved")
        except Exception as e:
            print("could not parse token response:", e)
            c.loop_stop()
            c.disconnect()
            return 1

    try:
        subscribe(c, cid)
        time.sleep(0.3)
        since = time.time()

        if cmd == "key":
            if len(args) < 2:
                usage()
                return 2
            c.publish(f"/remoteapp/tv/remote_service/{cid}/actions/sendkey", args[1])
            print("sent", args[1])
        elif cmd == "volup":
            c.publish(f"/remoteapp/tv/remote_service/{cid}/actions/sendkey", "KEY_VOLUMEUP")
            print("sent KEY_VOLUMEUP")
        elif cmd == "voldown":
            c.publish(f"/remoteapp/tv/remote_service/{cid}/actions/sendkey", "KEY_VOLUMEDOWN")
            print("sent KEY_VOLUMEDOWN")
        elif cmd == "mute":
            c.publish(f"/remoteapp/tv/remote_service/{cid}/actions/sendkey", "KEY_MUTE")
            print("sent KEY_MUTE")
        elif cmd == "power":
            c.publish(f"/remoteapp/tv/remote_service/{cid}/actions/sendkey", "KEY_POWER")
            print("sent KEY_POWER")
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
            if len(args) < 2:
                usage()
                return 2
            sid = SOURCES.get(args[1].lower(), args[1])
            c.publish(f"/remoteapp/tv/ui_service/{cid}/actions/changesource", json.dumps({"sourceid": sid}))
            print("switched to source", sid)
        elif cmd == "app":
            if len(args) < 2:
                usage()
                return 2
            app = APPS.get(args[1].lower())
            if not app:
                app = {"name": args[1], "urlType": 37, "storeType": 0, "url": args[1]}
            c.publish(f"/remoteapp/tv/ui_service/{cid}/actions/launchapp", json.dumps(app))
            print("launching", app["name"])
        elif cmd == "info":
            c.publish(f"/remoteapp/tv/platform_service/{cid}/actions/gettvinfo", "")
            c.publish(f"/remoteapp/tv/platform_service/{cid}/actions/getdeviceinfo", "")
            print("requested tv + device info")
        elif cmd == "raw":
            if len(args) < 2:
                usage()
                return 2
            c.publish(args[1], args[2] if len(args) > 2 else "")
            print("raw published")
        else:
            print("unknown command", cmd)
            return 2

        time.sleep(1.5)
        for ts, topic, payload in out:
            if ts > since:
                print("EVENT", topic, "=>", payload.strip()[:1200].replace("\n", " "))
        return 0
    finally:
        c.loop_stop()
        c.disconnect()


if __name__ == "__main__":
    sys.exit(main())
