#!/usr/bin/env python3
"""paird - pair with a Hisense VIDAA TV over MQTT and save tokens for tvctl.py."""
import argparse
import hashlib
import json
import os
import random
import ssl
import sys
import time

PATTERN = "38D65DC30F45109A369A86FCE866A85B"
VALUE_SUFFIX = "h!i@s#$v%i^d&a*a"
XOR = 0x569814772B03A968
DEFAULT_PORT = 36669
DEFAULT_CONFIG_DIR = os.environ.get("VIDAA_CONFIG_DIR", "/etc/vidaa")


def md5(s):
    return hashlib.md5(s.encode()).hexdigest().upper()


def get_uuid(uuid_file):
    try:
        with open(uuid_file) as f:
            u = f.read().strip()
            if u:
                return u
    except OSError:
        pass
    u = "02:%02x:%02x:%02x:%02x:%02x" % tuple(random.randrange(256) for _ in range(5))
    try:
        os.makedirs(os.path.dirname(uuid_file), exist_ok=True)
        with open(uuid_file, "w") as f:
            f.write(u)
        os.chmod(uuid_file, 0o644)
    except OSError:
        pass
    return u


def creds(u, ts=None):
    ts = int(time.time()) if ts is None else ts
    race = md5(f"{PATTERN}${u}")[:6]
    cid = f"{u}$his${race}_vidaacommon_001"
    user = f"his${ts ^ XOR}"
    rem = sum(int(d) for d in str(ts)) % 10
    vmd5 = md5(f"his{rem}{VALUE_SUFFIX}")[:6]
    pw = md5(f"{ts}${vmd5}")
    return cid, user, pw


def save_tokens(token_file, payload_str):
    data = json.loads(payload_str)
    if "accesstoken" not in data:
        return False
    now = int(time.time())
    tok = {
        "access_token": data["accesstoken"],
        "refresh_token": data.get("refreshtoken", ""),
        "access_token_time": int(data.get("accesstoken_time", now)),
        "refresh_token_time": int(data.get("refreshtoken_time", now)),
        "access_token_days": data.get("accesstoken_duration_day", 2),
        "refresh_token_days": data.get("refreshtoken_duration_day", 30),
    }
    os.makedirs(os.path.dirname(token_file), exist_ok=True)
    with open(token_file, "w") as f:
        json.dump(tok, f, indent=2)
    os.chmod(token_file, 0o600)
    return True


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


def main(argv=None):
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--host", default=os.environ.get("VIDAA_TV_IP", ""),
                   help="TV IP address (or set VIDAA_TV_IP)")
    p.add_argument("--port", type=int, default=int(os.environ.get("VIDAA_TV_PORT", DEFAULT_PORT)))
    p.add_argument("--config-dir", default=DEFAULT_CONFIG_DIR,
                   help="directory containing uuid, c.pem, c.key, token.json")
    p.add_argument("--cmd-file", default="/tmp/pair_cmd")
    p.add_argument("--log-file", default="/tmp/pair.log")
    args = p.parse_args(argv)

    if not args.host or args.host == "<TV_IP>":
        p.error("TV IP required via --host or VIDAA_TV_IP environment variable")

    import paho.mqtt.client as mqtt

    uuid_file = os.path.join(args.config_dir, "uuid")
    token_file = os.path.join(args.config_dir, "token.json")
    cert_file = os.path.join(args.config_dir, "c.pem")
    key_file = os.path.join(args.config_dir, "c.key")

    def log(*a):
        line = time.strftime("%H:%M:%S ") + " ".join(str(x) for x in a)
        with open(args.log_file, "a") as f:
            f.write(line + "\n")

    u = get_uuid(uuid_file)
    cid, user, pw = creds(u)
    log("START uuid=", u, "client_id=", cid)

    ctx = ssl.create_default_context()
    ctx.check_hostname = False
    ctx.verify_mode = ssl.CERT_NONE
    ctx.load_cert_chain(cert_file, key_file)

    connected = [False]

    def on_connect(c, ud, flags, rc):
        connected[0] = rc == 0
        log("CONNACK rc=", rc)
        if rc == 0:
            for t in [
                f"/remoteapp/mobile/{cid}/ui_service/data/authentication",
                f"/remoteapp/mobile/{cid}/ui_service/data/authenticationcode",
                f"/remoteapp/mobile/{cid}/ui_service/data/authenticationcodeclose",
                f"/remoteapp/mobile/{cid}/platform_service/data/tokenissuance",
                f"/remoteapp/mobile/{cid}/ui_service/data/tokenissuance",
                f"/remoteapp/mobile/{cid}/ui_service/data/state",
                f"/remoteapp/mobile/{cid}/platform_service/data/volume",
                "/remoteapp/mobile/broadcast/ui_service/state",
                "/remoteapp/mobile/broadcast/ui_service/volume",
                "/remoteapp/mobile/broadcast/platform_service/actions/volumechange",
            ]:
                c.subscribe(t)
                log("SUB", t)

    def on_message(c, ud, m):
        text = m.payload.decode("utf-8", "replace")
        log("MSG", m.topic, "=>", text[:400])
        if "tokenissuance" in m.topic:
            try:
                if save_tokens(token_file, text):
                    log("SAVED_TOKENS", token_file)
            except Exception as e:
                log("SAVE_TOKENS_ERR", e)

    def on_disconnect(c, ud, rc):
        connected[0] = False
        log("DISCONNECT rc=", rc)

    c = make_mqtt_client(mqtt, cid)
    c.username_pw_set(user, pw)
    c.tls_set_context(ctx)
    c.on_connect = on_connect
    c.on_message = on_message
    c.on_disconnect = on_disconnect
    c.connect(args.host, args.port, keepalive=60)
    c.loop_start()
    for _ in range(100):
        if connected[0]:
            break
        time.sleep(0.1)
    log("connected=", connected[0])

    last_cmd = ""
    try:
        while True:
            time.sleep(0.5)
            try:
                with open(args.cmd_file) as f:
                    cmd = f.read().strip()
            except OSError:
                continue
            if not cmd or cmd == last_cmd:
                continue
            last_cmd = cmd
            log("CMD", cmd)
            if cmd == "pair":
                c.publish(
                    f"/remoteapp/tv/ui_service/{cid}/actions/vidaa_app_connect",
                    json.dumps({"app_version": 2, "connect_result": 0, "device_type": "Mobile App"}),
                )
            elif cmd.startswith("pin "):
                code = cmd.split(" ", 1)[1].strip()
                c.publish(
                    f"/remoteapp/tv/ui_service/{cid}/actions/authenticationcode",
                    json.dumps({"authNum": code}),
                )
            elif cmd.startswith("key "):
                c.publish(
                    f"/remoteapp/tv/remote_service/{cid}/actions/sendkey",
                    cmd.split(" ", 1)[1].strip(),
                )
            elif cmd == "getvol":
                c.publish(f"/remoteapp/tv/platform_service/{cid}/actions/getvolume", "")
            elif cmd == "getstate":
                c.publish(f"/remoteapp/tv/ui_service/{cid}/actions/gettvstate", "")
            elif cmd == "gettoken":
                c.publish(f"/remoteapp/tv/platform_service/{cid}/data/gettoken", "")
            elif cmd == "quit":
                break
    finally:
        c.loop_stop()
        c.disconnect()
        log("STOP")
    return 0


if __name__ == "__main__":
    sys.exit(main())
