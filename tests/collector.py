"""Verify both directions of real TCP and UDP flows and exclude old bytes."""
import collections
import socket
import subprocess
import sys
from contextlib import ExitStack


def read_sample(pipe):
    rows = []
    while True:
        line = pipe.readline()
        if not line:
            raise RuntimeError("sensor exited before producing a sample")
        if line == "\n":
            return rows
        fields = line.split()
        if len(fields) == 5 and fields[0] == "lo0":
            rows.append(tuple(map(int, fields[1:])))


def test(binary):
    target = ("127.0.0.1", 0)
    with ExitStack() as stack:
        def local(kind):
            sock = stack.enter_context(socket.socket(socket.AF_INET, kind))
            sock.settimeout(3)
            sock.bind(target)
            return sock

        listener = local(socket.SOCK_STREAM)
        listener.listen()
        client = local(socket.SOCK_STREAM)
        client.connect(listener.getsockname())
        tcp = stack.enter_context(listener.accept()[0])
        tcp.settimeout(3)
        client.sendall(b"p" * 4096)
        assert len(tcp.recv(4096, socket.MSG_WAITALL)) == 4096
        udp = local(socket.SOCK_DGRAM)
        peer = local(socket.SOCK_DGRAM)
        peer.sendto(b"p" * 513, udp.getsockname())
        udp.recv(1024)
        proc = subprocess.Popen([binary, "--stdout", "lo0"], stdout=subprocess.PIPE, text=True)
        try:
            read_sample(proc.stdout)
            read_sample(proc.stdout)
            client.sendall(b"x" * 8192)
            assert len(tcp.recv(8192, socket.MSG_WAITALL)) == 8192
            tcp.sendall(b"y" * 2123)
            assert len(client.recv(2123, socket.MSG_WAITALL)) == 2123
            for packet in range(4):
                udp.sendto(b"x" * 113, peer.getsockname())
                assert len(peer.recv(1024)) == 113
                peer.sendto(b"y" * 367, udp.getsockname())
                assert len(udp.recv(1024)) == 367
            amounts = collections.defaultdict(lambda: [0, 0])
            for sample in range(3):
                for protocol, port, rx, tx in read_sample(proc.stdout):
                    amounts[protocol, port][0] += rx
                    amounts[protocol, port][1] += tx
            for protocol, sock, expected in ((6, tcp, [8192, 2123]), (17, udp, [1468, 452])):
                got = amounts[protocol, sock.getsockname()[1]]
                print(protocol, "rx/tx", got, "expected", expected)
                assert got == expected
        finally:
            proc.terminate()
            proc.wait(timeout=6)
    print("PASS existing flows, TCP and UDP increments")


test(sys.argv[1])
