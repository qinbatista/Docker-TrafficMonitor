"""Exercise an isolated instance on a random loopback port."""
import json
import secrets
import subprocess
import sys
import time
import urllib.error
import urllib.request
from contextlib import ExitStack


def docker(*args, data=None):
    return subprocess.check_output(["docker", *args], input=data, text=True, timeout=50).strip()


def call(path, body=None, token="", expected=200):
    headers = {"Authorization": "Bearer " + token} if token else {}
    req = urllib.request.Request(base + path, None if body is None else body.encode(), headers)
    try:
        reply = urllib.request.urlopen(req, timeout=5)
    except urllib.error.HTTPError as error:
        reply = error
    with reply:
        raw = reply.read()
        assert reply.status == expected, (reply.status, raw[:150])
        return json.loads(raw)


def ready():
    global base
    for attempt in range(60):
        endpoint = docker("port", cid, "8080/tcp")
        if endpoint.startswith("127.0.0.1:"):
            base = "http://" + endpoint
            try:
                return call("/health")
            except (OSError, urllib.error.URLError):
                pass
        time.sleep(.25)
    raise RuntimeError("API not ready")


with ExitStack() as cleanup:
    prefix = "traffic-check-" + secrets.token_hex(6)
    token = secrets.token_hex(32)
    for key in ("data", "secrets"):
        volume = prefix + "-" + key
        docker("volume", "create", "--label", "traffic.test=" + prefix, volume)
        cleanup.callback(docker, "volume", "rm", volume)
    storage = ["-v", prefix + "-data:/data", "-v", prefix + "-secrets:/run/secrets"]
    docker("run", "--rm", "-i", "--network=none", *storage, "python:3.12-slim-bookworm",
           "python", "-IB", "-c", "import os,sys; os.umask(0o077); "
           "open('/run/secrets/ingest','w').write(sys.stdin.read()); "
           "os.chown('/run/secrets/ingest',65532,65532);os.chown('/data',65532,65532)", data=token)
    cid = docker("run", "-d", "--pull=never", "--name", prefix, "--cap-drop=ALL", "--security-opt=no-new-privileges", "--read-only", "-p", "127.0.0.1::8080", *storage, sys.argv[1])
    cleanup.callback(docker, "rm", "-f", cid)
    try:
        assert ready()["sample_count"] == 0
        assert call("/v1/live")["fresh"] is False
        stamp = int(time.time()) - 2
        post = "/internal/sample"
        frame = f"{stamp} 1000\nen0 0 0 1000 800\nen1 0 0 14 16\nen0 6 4321 317 20\nen0 17 4321 2 7\n"
        call(post, frame, expected=401)
        call(post, frame + "en0 6 4321 1 3\n", token, 400)
        call(post, frame + "en0 6 65536 1 3\n", token, 400)
        assert call(post, frame, token)["stored"]
        assert not call(post, frame, token)["stored"]
        assert call("/v1/live")["rows"][0]["total_bytes"] == 1830
        assert call("/v1/live?port=4321&protocol=tcp")["rows"][0]["rx_bytes_per_second"] == 317
        assert call("/v1/live?scope=port&limit=1")["next_offset"] == 1
        assert call("/v1/live?scope=interface")["count"] == 2
        call("/v1/live?scope=device&port=1", expected=400)
        call("/v1/live?port=1&port=2", expected=400)
        call("/v1/traffic?limit=0", expected=400)
        call("/v1/traffic?bogus=1", expected=400)
        call("/v1/traffic?bucket=bad", expected=400)
        assert call(post, f"{stamp+1} 1000\nen0 0 0 1 10\nen0 6 4321 3 4\n", token)["stored"]
        assert call("/v1/traffic?scope=port&protocol=tcp")["rows"][0]["total_bytes"] == 344
        assert call(f"/v1/traffic?from={stamp}&to={stamp+1}")["rows"][0]["rx_bytes"] == 1014
        for resolution in ("second", "minute", "hour", "day", "total"):
            rows = call("/v1/traffic?bucket=" + resolution)["rows"]
            assert sum(r["total_bytes"] for r in rows) == 1841
        docker("restart", "-t", "4", cid)
        assert ready()["sample_count"] == 2
        assert call("/v1/traffic")["rows"][0]["total_bytes"] == 1841
        print("PASS ingest, filters, live rates, aggregation, duplicate rejection and restart")
    except Exception:
        print(docker("logs", "--tail", "12", cid), file=sys.stderr)
        raise
