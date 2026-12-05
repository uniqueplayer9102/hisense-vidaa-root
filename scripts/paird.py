import hashlib, json, os, random, ssl, sys, time
import paho.mqtt.client as mqtt

PATTERN = "38D65DC30F45109A369A86FCE866A85B"
VALUE_SUFFIX = "h!i@s#$v%i^d&a*a"
XOR = 0x569814772b03a968
HOST, PORT = "<TV_IP>", 36669
UUID_FILE = "/etc/vidaa/uuid"
CMD_FILE = "/tmp/pair_cmd"
LOG_FILE = "/tmp/pair.log"

def log(*a):
    line = time.strftime("%H:%M:%S ") + " ".join(str(x) for x in a)
    with open(LOG_FILE, "a") as f:
        f.write(line + "\n")

def md5(s):
    return hashlib.md5(s.encode()).hexdigest().upper()

def get_uuid():
    try:
        with open(UUID_FILE) as f:
            u = f.read().strip()
            if u:
                return u
    except OSError:
        pass
    u = "02:%02x:%02x:%02x:%02x:%02x" % tuple(random.randrange(256) for _ in range(5))
    try:
        with open(UUID_FILE, "w") as f:
            f.write(u)
        os.chmod(UUID_FILE, 0o644)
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

u = get_uuid()
cid, user, pw = creds(u)
log("START uuid=", u, "client_id=", cid)

ctx = ssl.create_default_context()
ctx.check_hostname = False
ctx.verify_mode = ssl.CERT_NONE
ctx.load_cert_chain("/etc/vidaa/c.pem", "/etc/vidaa/c.key")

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
    log("MSG", m.topic, "=>", m.payload.decode("utf-8", "replace")[:400])

def on_disconnect(c, ud, rc):
    connected[0] = False
    log("DISCONNECT rc=", rc)

c = mqtt.Client(client_id=cid, clean_session=True, protocol=mqtt.MQTTv311)
c.username_pw_set(user, pw)
c.tls_set_context(ctx)
c.on_connect = on_connect
c.on_message = on_message
c.on_disconnect = on_disconnect
c.connect(HOST, PORT, keepalive=60)
c.loop_start()
for _ in range(100):
    if connected[0]:
        break
    time.sleep(0.1)
log("connected=", connected[0])

last_cmd = ""
while True:
    time.sleep(0.5)
    try:
        with open(CMD_FILE) as f:
            cmd = f.read().strip()
    except OSError:
        continue
    if not cmd or cmd == last_cmd:
        continue
    last_cmd = cmd
    log("CMD", cmd)
    if cmd == "pair":
        c.publish(f"/remoteapp/tv/ui_service/{cid}/actions/vidaa_app_connect",
                  json.dumps({"app_version": 2, "connect_result": 0, "device_type": "Mobile App"}))
    elif cmd.startswith("pin "):
        code = cmd.split(" ", 1)[1].strip()
        c.publish(f"/remoteapp/tv/ui_service/{cid}/actions/authenticationcode",
                  json.dumps({"authNum": code}))
    elif cmd.startswith("key "):
        c.publish(f"/remoteapp/tv/remote_service/{cid}/actions/sendkey", cmd.split(" ", 1)[1].strip())
    elif cmd == "getvol":
        c.publish(f"/remoteapp/tv/platform_service/{cid}/actions/getvolume", "")
    elif cmd == "getstate":
        c.publish(f"/remoteapp/tv/ui_service/{cid}/actions/gettvstate", "")
    elif cmd == "gettoken":
        c.publish(f"/remoteapp/tv/platform_service/{cid}/data/gettoken", "")
    elif cmd == "quit":
        break

c.loop_stop()
c.disconnect()
log("STOP")
