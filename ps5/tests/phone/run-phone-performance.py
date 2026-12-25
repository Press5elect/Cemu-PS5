#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Press5elect
# Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
#
# Cemu-PS5 - what Phone GamePad costs a game, alone and with the game played from a network share.
#
#   run-phone-performance.py WORK --rpx cemu-gfx-test.rpx --host cemu-guest-host [--seconds N] [--rounds N] [--read MIB] [--link MBIT,MS]
#
# The graphics test program as an installed title that streams its own files while it draws (scene=3d drc=1 read=20:
# 20 MiB a second, about what a Wii U disc gives; ps5/tests/guest/gfx), played four ways, in turns:
#   alone         from this machine's disk, no phone
#   phone         a phone gets the GamePad's picture
#   share         from an SMB share (this machine's Samba, a server of the test's own), no phone
#   phone+share   both at once
# The PC's CPU draws too (Mesa's lavapipe), so the frame rate is no console's; what counts is how the four differ. The
# phone is a stand-in that answers each picture as the page does without drawing it; it and the share's server have a
# processor of their own, as they are other machines in use. Without smbd the last two are left out, and said so.
# --link gives the console one network connection for both, MBIT megabits a second in all with MS milliseconds each
# way, in place of this machine's own, which has no limit: a relay in front of the share's server and the phone's side.
# Exit status 0 when every run played, every block read was right and every phone got pictures.
import argparse
import base64
import getpass
import os
import queue
import re
import shutil
import signal
import socket
import statistics
import struct
import subprocess
import sys
import threading
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent / "guest"))
from importlib import import_module

live = import_module("run-settings-live")
KEY = "performance-test"
PORT, SMB = 3312, 4459


class Link:
    """The console's one connection: what goes through it, either way, takes its turn and its time."""

    def __init__(self, mbit, ms):
        self.rate, self.delay = mbit * 1e6 / 8, ms / 1000
        self.lock, self.free = threading.Lock(), 0.0

    def relay(self, port, to):
        s = socket.create_server(("127.0.0.1", port))

        def serve():
            while True:
                near = s.accept()[0]
                try:
                    far = socket.create_connection(("127.0.0.1", to), 2)
                except OSError:
                    near.close()
                    continue
                for a, b in ((near, far), (far, near)):
                    a.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
                    ready = queue.Queue(64)
                    threading.Thread(target=self.take, args=(a, ready), daemon=True).start()
                    threading.Thread(target=self.give, args=(b, ready), daemon=True).start()

        threading.Thread(target=serve, daemon=True).start()

    def take(self, a, ready):
        data = b"1"
        while data:
            try:
                data = a.recv(16384)
            except OSError:
                data = b""
            with self.lock:
                self.free = max(self.free, time.monotonic()) + len(data) / self.rate
                at = self.free
            ready.put((at + self.delay, data))

    def give(self, b, ready):
        while True:
            at, data = ready.get()
            time.sleep(max(0, at - time.monotonic()))
            try:
                if data:
                    b.sendall(data)
                else:
                    return b.shutdown(socket.SHUT_WR)
            except OSError:
                pass


class Phone(threading.Thread):
    """The page's side of the connection (phone/PhoneServer.h) without a screen."""

    def __init__(self, port=PORT):
        super().__init__(daemon=True)
        self.port, self.last, self.link = port, None, None
        self.stop, self.pictures, self.error = False, 0, ""

    def run(self):
        while not self.stop:
            try:
                self.talk()
            except (OSError, EOFError) as e:
                self.error = str(e)
                time.sleep(0.2)

    def exactly(self, s, n):
        data = b""
        while len(data) < n:
            got = s.recv(n - len(data))
            if not got:
                raise EOFError("closed")
            data += got
        return data

    def send(self, s, payload):
        s.sendall(bytes([0x82, 0x80 | len(payload)]) + b"\0\0\0\0" + payload)

    def talk(self):
        with socket.create_connection(("127.0.0.1", self.port), 2) as s:
            self.link = s
            s.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
            s.sendall(f"GET /ws?key={KEY} HTTP/1.1\r\nHost: 127.0.0.1:{PORT}\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
                      f"Sec-WebSocket-Version: 13\r\nSec-WebSocket-Key: {base64.b64encode(b'0123456789abcdef').decode()}\r\n\r\n".encode())
            head = b""
            while not head.endswith(b"\r\n\r\n"):
                head += self.exactly(s, 1)
            if b" 101 " not in head:
                raise OSError(head.split(b"\r\n")[0].decode())
            while not self.stop:
                first, length = self.exactly(s, 2)
                if length == 126:
                    length = struct.unpack(">H", self.exactly(s, 2))[0]
                elif length == 127:
                    length = struct.unpack(">Q", self.exactly(s, 8))[0]
                self.message(s, first & 15, self.exactly(s, length))

    def message(self, s, kind, data):
        if kind == 9:
            s.sendall(bytes([0x8A, 0x80 | len(data)]) + b"\0\0\0\0" + data)
        elif kind == 2 and data[0] == 1:  # a picture: it is shown; and once a second, the page is still there
            self.pictures += 1
            self.last = data[5:]
            self.send(s, b"\3" + data[1:5])
            if self.pictures % 30 == 0:
                self.send(s, b"\4")


def samba(work, share):
    folder = work / "samba"
    for name in ("private", "lock", "state", "cache", "pid"):
        (folder / name).mkdir(parents=True, exist_ok=True)
    (folder / "smb.conf").write_text(f"""[global]
  smb ports = {SMB}
  bind interfaces only = yes
  interfaces = lo
  map to guest = Bad User
  guest account = {'nobody' if os.geteuid() == 0 else os.environ.get('USER', 'nobody')}
  disable netbios = yes
  load printers = no
  printcap name = /dev/null
  private dir = {folder}/private
  lock directory = {folder}/lock
  state directory = {folder}/state
  cache directory = {folder}/cache
  pid directory = {folder}/pid
  log file = {folder}/log.%m
[games]
  path = {share}
  read only = yes
  guest ok = yes
  force user = {getpass.getuser()}
""")
    server = subprocess.Popen(["taskset", "-c", OTHERS, shutil.which("smbd"), "--foreground", "--no-process-group", "-s", folder / "smb.conf"],
                              stdin=subprocess.DEVNULL, stdout=open(folder / "out.log", "w"), stderr=subprocess.STDOUT, start_new_session=True)  # it ends its whole group
    for _ in range(50):
        # looked for, not tried: smbd ends when its first connection closes at once
        if f"0100007F:{SMB:04X} 00000000:0000 0A" in Path("/proc/net/tcp").read_text():
            return server
        time.sleep(0.1)
    server.kill()
    sys.exit(f"the test's Samba does not answer: {folder}/out.log")


def play(a, work, name):
    """One run: {what: number}"""
    share, phone = "share" in name, "phone" in name
    folder = work / "run"
    shutil.rmtree(folder, ignore_errors=True)
    command = ["taskset", "-c", CONSOLE, a.host, "--rpx", a.rpx, "--work", folder, "--play", str(a.seconds), "--output", "1280x720",
               "--games", "/smb/net" if share else work / "games"]
    command += ["--net", f"smb://guest@127.0.0.1:{SMB + 1 if a.link else SMB}/games"] if share else []
    command += ["--phone", KEY] if phone else []
    log = work / f"{name}.log"
    client = Phone(PORT + 1 if a.link else PORT)
    with open(log, "w") as out:
        run = subprocess.Popen(list(map(str, command)), stdout=out, stderr=subprocess.STDOUT)
        if phone:
            client.start()
        try:
            status = run.wait(a.seconds + 90)
        except subprocess.TimeoutExpired:
            run.kill()
            status = "a HANG"
    client.stop = True
    text = log.read_text(errors="replace")
    if status != 0:
        sys.exit(f"{name}: status {status}\n" + text[-1500:])
    measure = re.search(r"play: MEASURE seconds ([\d.]+) cpu ([\d.]+)", text)
    fps = re.search(r"play: perf: .*?([\d.]+) (?:FPS|pictures a second)", text)
    reads = re.findall(r"gfx: read (\d+) KiB in (\d+) ms, a block at most (\d+) us, (\d+) wrong", text)
    result = {"cpu": 100 * float(measure[2]) / float(measure[1]), "text": text}
    result["read"] = statistics.mean(int(k) / 1024 / (int(ms) / 1000) for k, ms, _, _ in reads) if reads else 0
    result["block"] = max(int(us) / 1000 for _, _, us, _ in reads) if reads else 0
    result["wrong"] = sum(int(w) for *_, w in reads)
    result["perf"] = [l for l in text.splitlines() if l.startswith("play: perf")]
    result["phone"] = [l for l in text.splitlines() if l.startswith("phone: ")]
    result["pictures"] = client.pictures
    return result


def main():
    os.sched_setaffinity(0, set(map(int, OTHERS.split(","))))
    p = argparse.ArgumentParser()
    p.add_argument("work", type=Path)
    p.add_argument("--rpx", required=True)
    p.add_argument("--host", required=True)
    p.add_argument("--seconds", type=int, default=10)
    p.add_argument("--rounds", type=int, default=1)
    p.add_argument("--read", type=int, default=20)
    p.add_argument("--link")
    p.add_argument("--args", default="scene=3d drc=1")
    a = p.parse_args()
    work = a.work.resolve()
    shutil.rmtree(work, ignore_errors=True)
    live.title(work / "games/base", Path(a.rpx).read_bytes(), "base", "cemu-gfx-test.rpx", f"{a.args} read={a.read} frames=1000000")
    with open(work / "games/base/content/stream.bin", "wb") as f:
        for block in range(1024):  # 256 MiB, each block with its number and noise
            f.write(struct.pack(">I", block) + os.urandom(1020) * 257 + bytes(256 * 1024 - 4 - 1020 * 257))
    ways = ["alone", "phone", "share", "phone+share"]
    server = None
    if shutil.which("smbd"):
        server = samba(work, work / "games")
    else:
        print("no smbd: the network share is not measured")
        ways = ways[:2]
    if a.link:
        link = Link(*map(float, a.link.split(",")))
        link.relay(SMB + 1, SMB)
        link.relay(PORT + 1, PORT)
    results = {w: [] for w in ways}
    try:
        for _ in range(a.rounds):
            for w in ways:
                r = play(a, work, w)
                results[w].append(r)
                print(f"== {w}: CPU {r['cpu']:.0f} % of a core; {r['read']:.1f} MiB/s read, a block at most {r['block']:.1f} ms, {r['wrong']} wrong")
                print("\n".join(r["perf"] + r["phone"]), flush=True)
    finally:
        if server:
            server.send_signal(signal.SIGTERM)
            server.wait(10)
    ok = all(r["wrong"] == 0 and r["read"] > 0 and ("phone" not in w or r["pictures"] > 0) for w in ways for r in results[w])
    print("phone performance:", "passed" if ok else "FAILED")
    return 0 if ok else 1


CPUS = sorted(os.sched_getaffinity(0))
CONSOLE, OTHERS = (",".join(map(str, CPUS[:-1])), str(CPUS[-1])) if len(CPUS) > 1 else ("0", "0")
if __name__ == "__main__":
    sys.exit(main())
