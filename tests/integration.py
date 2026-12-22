"""Exercise an isolated instance on a random loopback port."""
import json
import secrets
import struct
import subprocess
import sys
import time
import urllib.error
import urllib.request
import zlib
from contextlib import ExitStack


def docker(*args, data=None):
    return subprocess.check_output(["docker", *args], input=data, text=True, timeout=50).strip()


def call(path, body=None, token="", expected=200, plain=False):
    headers = {"Authorization": "Bearer " + token} if token else {}
    req = urllib.request.Request(base + path, None if body is None else body.encode(), headers)
    try:
        reply = urllib.request.urlopen(req, timeout=5)
    except urllib.error.HTTPError as error:
        reply = error
    with reply:
        raw = reply.read()
        assert reply.status == expected, (reply.status, raw[:150])
        if plain:
            assert reply.headers.get_content_type() == "text/plain"
            assert reply.headers.get_content_charset() == "utf-8"
            return raw.decode("utf-8")
        assert reply.headers.get_content_type() == "application/json"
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


def read_image(key, rows, query=""):
    endpoint = base + "/v1/month?format=png" + query
    request = urllib.request.Request(endpoint, headers={"Authorization": "Bearer " + key})
    with urllib.request.urlopen(request, timeout=5) as reply:
        assert reply.headers.get_content_type() == "image/png"
        assert reply.headers.get_content_disposition() == "inline"
        assert "no-store" in reply.headers.get("Cache-Control", "")
        data = reply.read()
    assert data.startswith(b"\x89PNG\r\n\x1a\n") and key.encode() not in data
    pos = 8
    for expected in (b"IHDR", b"IDAT", b"IEND"):
        length, kind = struct.unpack_from(">I4s", data, pos)
        assert kind == expected
        payload = data[pos + 8:pos + 8 + length]
        crc, = struct.unpack_from(">I", data, pos + 8 + length)
        assert crc == zlib.crc32(kind + payload)
        if kind == b"IHDR":
            width, height, depth, color = struct.unpack_from(">IIBB", payload)
            assert (width, height) == (1170, 3 * (74 + rows * 18))
            assert depth == 8 and color == 2
        elif kind == b"IDAT":
            scanlines = zlib.decompress(payload)
        pos += length + 12
    assert pos == len(data) and len(scanlines) == (width * 3 + 1) * height
    return scanlines


def check_compact_image(monthly):
    pixels = read_image(monthly, 2)
    stride = 1170 * 3 + 1

    def edge(y):
        index = y * 3 * stride + 1
        return pixels[index:index + 3].hex()

    assert edge(0) == edge(74) == "0d1624"
    assert edge(30) == "304560" and edge(52) == "1b3451"
    assert edge(92) == edge(109) == "132134"
    summary = slice(52 * 3 * stride, 74 * 3 * stride)
    row = slice(74 * 3 * stride, 92 * 3 * stride)
    assert bytes.fromhex("6ae0c2") in pixels[summary]
    assert bytes.fromhex("81baff") in pixels[summary]
    first = read_image(monthly, 1, "&limit=1")
    second = read_image(monthly, 1, "&offset=1")
    assert first[summary] == pixels[summary] == second[summary]
    assert first[row] == pixels[row] and second[row] != first[row]
    read_image(monthly, 0, "&offset=65535")


def check_table(text):
    lines = text.splitlines()
    assert [line.split() for line in lines[:6]] == [
        ["本月", "上传", "下载", "合计", "端口"],
        ["单位", "B", "B", "B"],
        ["总计", "826", "1015", "1841", "—"],
        ["─" * 16],
        ["1", "99", "999", "1098", "4322"],
        ["2", "31", "322", "353", "4321"],
    ]
    assert "\u2003" in lines[4] and "\u2003" in lines[5]


def check_display_units(stamp, token, monthly):
    # The top three ports round to the same amount. Rank before rounding.
    frame = (f"{stamp} 1000\nen0 0 0 1800000000 2700000000\n"
             "en0 6 65535 2500 80000\nen0 6 80 4500 78000\nen0 17 443 1 82500\n")
    assert call("/internal/sample", frame, token)["stored"]
    report = call("/v1/month?limit=3", token=monthly)
    assert [p["port"] for p in report["ports"]] == [443, 80, 65535]
    lines = [line.split() for line in report["summary"].splitlines()]
    assert lines[1:3] == [["单位", "MB", "MB", "MB"], ["总计", "2700", "1800", "4500", "—"]]
    assert lines[4:8] == [
        ["单位", "KB", "KB", "KB"],
        ["1", "83", "<1", "83", "443"],
        ["2", "78", "5", "83", "80"],
        ["3", "80", "3", "83", "65535"],
    ]
    assert report["device"]["total_bytes"] == 4500001841
    assert "第 1–3 名" in report["summary"]
    read_image(monthly, 3, "&limit=3")
    assert "本页无端口数据" in call("/v1/month?offset=99", token=monthly)["summary"]


def check_full_page(stamp, token, monthly):
    lines = "".join(f"en0 6 {port} 1000 2000\n" for port in range(10000, 10032))
    frame = f"{stamp} 1000\nen0 0 0 1 1\n" + lines
    assert call("/internal/sample", frame, token)["stored"]
    read_image(monthly, 32, "&limit=32")
    read_image(monthly, 10)
    read_image(monthly, 5, "&offset=32&limit=32")


with ExitStack() as cleanup:
    prefix = "traffic-check-" + secrets.token_hex(6)
    token = secrets.token_hex(32)
    monthly = secrets.token_hex(32)
    for key in ("data", "secrets"):
        volume = prefix + "-" + key
        docker("volume", "create", "--label", "traffic.test=" + prefix, volume)
        cleanup.callback(docker, "volume", "rm", volume)
    storage = ["-v", prefix + "-data:/data", "-v", prefix + "-secrets:/run/secrets"]
    docker("run", "--rm", "-i", "--network=none", *storage, "python:3.12-slim-bookworm",
           "python", "-IB", "-c", "import os,sys; os.umask(0o077); "
           "keys=sys.stdin.read().split(); "
           "open('/run/secrets/ingest','w').write(keys[0]); "
           "open('/run/secrets/monthly','w').write(keys[1]); "
           "os.chown('/run/secrets/monthly',65532,65532); "
           "os.chown('/run/secrets/ingest',65532,65532);os.chown('/data',65532,65532)", data=token+" "+monthly)
    cid = docker("run", "-d", "--pull=never", "--name", prefix, "--cap-drop=ALL", "--security-opt=no-new-privileges", "--read-only", "-p", "127.0.0.1::8080", *storage, sys.argv[1])
    cleanup.callback(docker, "rm", "-f", cid)
    try:
        assert ready()["sample_count"] == 0
        assert call("/v1/live")["fresh"] is False
        # Keep the two samples inside one UTC calendar month, including at midnight.
        while time.gmtime(time.time() - 2)[:2] != time.gmtime(time.time() + 6)[:2]:
            time.sleep(1)
        stamp = int(time.time()) - 2
        post = "/internal/sample"
        frame = f"{stamp} 1000\nen0 0 0 1000 800\nen1 0 0 14 16\nen0 6 4321 317 20\nen0 17 4321 2 7\n"
        call(post, frame, expected=401)
        call(post, frame, monthly, 401)
        mobile = "/v1/month?format=text&limit=10"
        call("/v1/month?format=png", expected=401)
        call("/v1/month?format=png", token=token, expected=401)
        call("/v1/month?format=png&limit=33", token=monthly, expected=400)
        read_image(monthly, 0)
        denied = call("/v1/month", expected=401)
        assert denied["summary"] == denied["error"] == call(mobile, expected=401, plain=True)
        assert "验证失败" in denied["summary"] and monthly not in denied["summary"] and token not in denied["summary"]
        call("/v1/month", token=token, expected=401)
        for bad in ("limit=0", "limit=1001", "limit=1&limit=2", "offset=-1", "from=1", "format=pdf", "format=json&format=text"):
            call("/v1/month?" + bad, token=monthly, expected=400)
        assert call("/v1/month", token=monthly)["ports"] == []
        assert "本月暂无采样" in call(mobile, token=monthly, plain=True)
        assert "参数" in call(mobile + "&offset=-1", token=monthly, expected=400, plain=True)
        call(post, frame + "en0 6 4321 1 3\n", token, 400)
        call(post, frame + "en0 6 65536 1 3\n", token, 400)
        assert call(post, frame, token)["stored"]
        assert not call(post, frame, token)["stored"]
        assert call("/v1/live")["rows"][0]["total_bytes"] == 1830
        assert call("/v1/month", token=monthly)["device"]["total_bytes"] == 1830
        assert call("/v1/live?port=4321&protocol=tcp")["rows"][0]["rx_bytes_per_second"] == 317
        assert call("/v1/live?scope=port&limit=1")["next_offset"] == 1
        assert call("/v1/live?scope=interface")["count"] == 2
        call("/v1/live?scope=device&port=1", expected=400)
        call("/v1/live?port=1&port=2", expected=400)
        call("/v1/traffic?limit=0", expected=400)
        call("/v1/traffic?bogus=1", expected=400)
        call("/v1/traffic?bucket=bad", expected=400)
        assert call(post, f"{stamp+1} 1000\nen0 0 0 1 10\nen0 6 4321 3 4\nen0 6 4322 999 99\n", token)["stored"]
        assert call("/v1/traffic?scope=port&protocol=tcp&port=4321")["rows"][0]["total_bytes"] == 344
        assert call(f"/v1/traffic?from={stamp}&to={stamp+1}")["rows"][0]["rx_bytes"] == 1014
        for resolution in ("second", "minute", "hour", "day", "total"):
            rows = call("/v1/traffic?bucket=" + resolution)["rows"]
            assert sum(r["total_bytes"] for r in rows) == 1841
        page = call("/v1/month?limit=1", token=monthly)
        assert page["ports"][0]["port"] == 4322 and page["next_offset"] == 1
        report = call("/v1/month", token=monthly)
        assert report["device"] == {"total_bytes": 1841, "tx_bytes": 826, "rx_bytes": 1015}
        assert [p["total_bytes"] for p in report["ports"]] == [1098, 353]
        check_table(report["summary"])
        check_compact_image(monthly)
        assert report["port_count"] == 2 and report["next_offset"] is None
        message = call(mobile, token=monthly, plain=True)
        assert message == report["summary"] and len(message.splitlines()) >= 7
        assert call("/v1/month?format=json", token=monthly)["ports"] == report["ports"]
        assert call("/v1/month?offset=1", token=monthly)["ports"] == report["ports"][1:]
        docker("restart", "-t", "4", cid)
        assert ready()["sample_count"] == 2
        assert call("/v1/traffic")["rows"][0]["total_bytes"] == 1841
        assert call("/v1/month", token=monthly)["ports"] == report["ports"]
        check_display_units(stamp + 2, token, monthly)
        check_full_page(stamp + 3, token, monthly)
        print("PASS PNG, phone table, counters, read key isolation, text and JSON reports, useful errors, ranking and restart")
    except Exception:
        print(docker("logs", "--tail", "12", cid), file=sys.stderr)
        raise
