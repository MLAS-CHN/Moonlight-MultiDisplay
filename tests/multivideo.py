"""Drive the common-c loopback client with issued ports unrelated to the RTSP port."""
import contextlib
import select
import threading
import socket
import struct
import subprocess
import sys


def frame(index, part=0, count=1):
    rtp = struct.pack("!BBHIII", 0x90, 0, part, 90000, 0, 0)
    flags = 1 | (4 if not part else 0) | (2 if part == count - 1 else 0)
    video = struct.pack("<IIBBBBI", part << 8, 1, flags, 0, 0x10, 0, (count << 22) | (part << 12))
    header = b"" if part else struct.pack("<BH B H H", 1, 0, 2, 12 if count == 1 else 4, 0)
    return (rtp + video + header).ljust(1040, bytes([65 + index + 2*part]))


def run(executable, case, encoded=None):
    legacy = case in ("legacy", "fec-recovery", "fec-failure")
    single = case == "single-secondary"
    reject = not legacy and case not in ("success", "rollback", "single-secondary", "deferred")
    with contextlib.ExitStack() as stack:
        def bind(kind):
            sock = stack.enter_context(socket.socket(socket.AF_INET, kind))
            sock.bind(("127.0.0.1", 0))
            sock.settimeout(4)
            return sock

        listener = bind(socket.SOCK_STREAM)
        listener.listen()
        audio, *video = [bind(socket.SOCK_DGRAM) for _ in range(3)]
        ports = [sock.getsockname()[1] for sock in video]
        tokens = ["0123456789ABCDEF", "FEDCBA9876543210"]
        proc = stack.enter_context(subprocess.Popen(
            [executable, str(listener.getsockname()[1]), "reject" if reject else case],
            stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True))
        stack.callback(lambda: proc.kill() if proc.poll() is None else None)
        control_port = int(proc.stdout.readline())
        count = 1 if legacy or single else 2
        commands = ["OPTIONS", "DESCRIBE", "audio"] + list(range(count)) + ["control", "ANNOUNCE", "PLAY"]
        for seq, command in enumerate(commands, 1):
            with listener.accept()[0] as conn:
                conn.settimeout(4)
                with conn.makefile("rb") as reader:
                    method, target, _ = reader.readline().decode().split()
                    headers = {}
                    while True:
                        line = reader.readline().decode().strip()
                        if not line:
                            break
                        key, value = line.split(":", 1)
                        headers[key.lower()] = value.strip()
                    body = reader.read(int(headers.get("content-length", "0"))).decode()
                assert headers["cseq"] == str(seq)
                extra = payload = ""
                last = False
                if command == "DESCRIBE":
                    payload = "a=rtpmap:98 AV1/90000\r\n"
                    payload += "a=x-ss-general.encryptionSupported:1\r\n"
                    if not legacy and case != "missing-version":
                        payload += "a=x-ss-multivideo.version:1\r\n"
                    if not legacy:
                        payload += "a=x-nv-video[0].refPicInvalidation:1\r\n"
                        payload += "a=x-ss-multivideo.monitorMask:" + ("1" if case == "offline" else "5") + "\r\n"
                    if case == "duplicate-mask":
                        payload += "a=x-ss-multivideo.monitorMask:5\r\n"
                    last = case in ("offline", "missing-version", "duplicate-mask")
                elif command in ("audio", "control"):
                    port = audio.getsockname()[1] if command == "audio" else control_port
                    assert method == "SETUP" and target.startswith("streamid=" + command)
                    extra = f"Transport: server_port={port}\r\nSession: DEADBEEFCAFE;timeout = 90\r\n"
                    extra += "X-SS-Ping-Payload: 1111111111111111\r\n" if command == "audio" else "X-SS-Connect-Data: 0042\r\n"
                    if legacy:
                        extra = extra.replace("Data: 0042", "Data: 42")
                    if case.startswith(command + "-"):
                        old, new = {
                            "audio-port": ("server_port=", "ignored="),
                            "audio-token": ("1111", "GGGG"),
                            "control-port": ("server_port=", "ignored="),
                            "control-audio": (str(port), str(audio.getsockname()[1])),
                            "control-video": (str(port), str(ports[1])),
                            "control-session": ("DEAD", "BEAD"),
                            "control-data": ("0042", "4294967296"),
                        }[case]
                        extra = extra.replace(old, new)
                        last = True
                elif isinstance(command, int):
                    i = command
                    assert method == "SETUP" and target == f"streamid=video/{i}/0"
                    assert headers["session"] == "DEADBEEFCAFE"
                    if legacy:
                        assert "x-ml-multivideo" not in headers
                    else:
                        assert headers["x-ml-multivideo"] == "1" and headers["x-ml-monitor-id"] == str(2 - 2*i)
                        extra = f"X-SS-MultiVideo: 1\r\nX-SS-Stream-Id: {i}\r\nX-SS-Monitor-Id: {2-2*i}\r\n"
                    extra += f"Transport: server_port={ports[i]}\r\nSession: DEADBEEFCAFE;timeout = 90\r\nX-SS-Ping-Payload: {tokens[i]}\r\n"
                    if reject and i == 1 and not case.startswith("control-"):
                        old, new = {
                            "bad-port": (str(ports[i]), "123abc"),
                            "missing-port": ("server_port=", "ignored="),
                            "duplicate-port": (str(ports[i]), str(ports[0])),
                            "duplicate-token": (tokens[i], tokens[0]),
                            "wrong-stream": ("Stream-Id: 1", "Stream-Id: 0"),
                            "wrong-monitor": ("Monitor-Id: 0", "Monitor-Id: 2"),
                            "duplicate-header": ("Stream-Id: 1", "Stream-Id: 1\r\nx-ss-stream-id: 1"),
                        }[case]
                        extra = extra.replace(old, new)
                        last = True
                elif command == "ANNOUNCE":
                    assert method == command and f"m=video {ports[0]} " in body
                    if legacy:
                        assert "multivideo" not in body
                    elif single:
                        assert "x-ml-video.configuredBitrateKbps:30000 " in body
                        assert "a=x-ml-multivideo.streamCount:1 " in body and "x-nv-video[1]" not in body
                    else:
                        for field in ("x-ml-multivideo.version:1", "x-ml-multivideo.streamCount:2",
                                      "x-nv-video[1].clientViewportWd:640", "x-nv-video[1].maxFPS:30",
                                      "x-nv-vqos[0].bw.maximumBitrateKbps:30000",
                                      "x-nv-vqos[1].bw.maximumBitrateKbps:10000",
                                      "x-ml-multivideo.independentBitrate:1",
                                      "x-ml-video.configuredBitrateKbps:40000"):
                            assert body.count("a=" + field + " \r\n") == 1, field
                else:
                    assert method == command
                conn.sendall(f"RTSP/1.0 200 OK\r\nCSeq: {seq}\r\n{extra}Content-Length: {len(payload)}\r\n\r\n{payload}".encode())
            if last:
                break
        if not reject and case != "rollback":
            if case == "deferred":
                watchdog = threading.Timer(10, proc.kill)
                watchdog.start()
                stack.callback(watchdog.cancel)
                assert any(line.strip() == "waiting-for-renderers" for line in proc.stdout)
                assert not select.select(video, [], [], 0.2)[0], "PING before decoder readiness"
                proc.stdin.write("R\n")
                proc.stdin.flush()
            peers = []
            for i in range(count):
                data, peer = video[i].recvfrom(64)
                assert data == tokens[i].encode() + struct.pack("!I", 1)
                peers.append(peer)
            assert len(set(peers)) == count
            for i in reversed(range(count)):
                if not legacy:
                    video[1-i].sendto(frame(1-i), peers[i])
                elif case == "fec-recovery":
                    # One data shard and one identical parity shard. Lose the data.
                    parity = bytearray(frame(i))
                    struct.pack_into("!H", parity, 2, 1)
                    struct.pack_into("<I", parity, 28, (1 << 22) | (1 << 12) | (100 << 4))
                    video[i].sendto(parity, peers[i])
                elif case == "fec-failure":
                    # Abandon two missing data shards when the next IDR arrives.
                    partial = bytearray(frame(i, 0, 3))
                    struct.pack_into("<I", partial, 28, (3 << 22) | (20 << 4))
                    video[i].sendto(partial, peers[i])
                    next_idr = bytearray(frame(i))
                    struct.pack_into("!HI", next_idr, 2, 4, 91500)
                    struct.pack_into("<II", next_idr, 16, 3 << 8, 2)
                    video[i].sendto(next_idr, peers[i])
                else:
                    video[i].sendto(frame(i), peers[i])
            if encoded:
                watchdog = threading.Timer(15, proc.kill)
                watchdog.start()
                stack.callback(watchdog.cancel)
                for sequence in range(2):
                    if sequence:
                        for line in proc.stdout:
                            if line.strip() == "secondary-ready":
                                break
                            print(line.rstrip())
                        else:
                            raise AssertionError("Secondary decoder did not restart")
                    for i in (1, 0):
                        data = encoded[i]
                        assert 0 < len(data) <= 1000
                        packet = bytearray(frame(i)[:36]) + struct.pack("<H", len(data) + 8) + bytes(2) + data
                        struct.pack_into("!HI", packet, 2, sequence, 90000 + 3000 * sequence)
                        struct.pack_into("<II", packet, 16, sequence << 8, sequence + 1)
                        video[i].sendto(packet.ljust(1040, b"\0"), peers[i])
            elif not legacy:
                for part in (0, 2, 1):
                    for i in reversed(range(count)):
                        video[i].sendto(frame(i, part, 3), peers[i])
                if case == "deferred":
                    # Hold the first IDR in the decoder while 20 frames arrive.
                    for number in range(2, 22):
                        packet = bytearray(frame(0))
                        struct.pack_into("!HI", packet, 2, number + 1, 90000 + 1500 * (number - 1))
                        struct.pack_into("<II", packet, 16, (number + 1) << 8, number)
                        video[0].sendto(packet, peers[0])
        output, _ = proc.communicate(timeout=15 if encoded else 6)
        if encoded:
            print(output.rstrip())
        assert proc.returncode == 0, (case, proc.returncode, output)
        print(case, "passed")


if __name__ == "__main__":
    if len(sys.argv) == 4:
        from pathlib import Path
        run(sys.argv[1], "success", [Path(path).read_bytes() for path in sys.argv[2:]])
        sys.exit(0)
    for scenario in ("success", "deferred", "legacy", "fec-recovery", "fec-failure", "single-secondary", "rollback", "offline", "missing-version", "duplicate-mask",
                     "bad-port", "missing-port", "duplicate-port", "duplicate-token", "wrong-stream",
                     "wrong-monitor", "duplicate-header", "audio-port", "audio-token", "control-port",
                     "control-audio", "control-video", "control-session", "control-data"):
        run(sys.argv[1], scenario)
