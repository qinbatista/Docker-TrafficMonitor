"""Exercise both TCP half-closes through the actual IPv6-to-loopback adapter."""
import socket
import subprocess
import sys
import time
from contextlib import contextmanager


@contextmanager
def relay(binary, port, target):
    child = subprocess.Popen([binary, str(port), str(target), "::1"])
    try:
        yield child
    finally:
        if child.poll() is None:
            child.terminate()
        child.wait(timeout=5)


def connect(child, port):
    deadline = time.monotonic() + 3
    while True:
        try:
            return socket.create_connection(("::1", port), timeout=3)
        except ConnectionRefusedError:
            if child.poll() is not None or time.monotonic() >= deadline:
                raise
            time.sleep(0.02)


def read_all(stream):
    data = bytearray()
    while block := stream.recv(8192):
        data.extend(block)
    return bytes(data)


def check(binary):
    with socket.socket(socket.AF_INET6) as probe, socket.socket() as server:
        server.bind(("127.0.0.1", 0))
        server.listen()
        server.settimeout(3)
        target = server.getsockname()[1]
        probe.bind(("::1", 0))
        port = probe.getsockname()[1]
        probe.close()
        for address in ("::", "::ffff:127.0.0.1"):
            invalid = subprocess.run([binary, str(port), str(target), address], timeout=3)
            assert invalid.returncode == 2

        payload = bytes(range(256)) * 513
        with relay(binary, port, target) as child:
            for i in range(64):
                with connect(child, port) as client, server.accept()[0] as backend:
                    backend.settimeout(3)
                    first, second = (client, backend) if i % 2 == 0 else (backend, client)
                    first.sendall(b"request")
                    first.shutdown(socket.SHUT_WR)
                    assert read_all(second) == b"request"
                    # Only send the reply once the request direction is at EOF.
                    second.sendall(payload)
                    second.shutdown(socket.SHUT_WR)
                    assert read_all(first) == payload
            assert child.poll() is None
    print("PASS IPv6-only listener, 64 bidirectional half-closes and complete multi-buffer responses")


if __name__ == "__main__":
    check(sys.argv[1])
