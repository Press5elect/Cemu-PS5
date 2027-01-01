#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Press5elect
# Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
#
# Cemu-PS5 - online play from the files to the friends list, without anyone's server and without anything of a real Wii U:
#   the otp.bin, seeprom.bin, certificates and accounts are made up here; cemu-guest-host --online-from finds and takes them as
#   the account page does, and chooses the "Custom" service; the program then asks for what a game asks for, from an HTTPS server
#   and a friends server on 127.0.0.1.
#   run-online-test.py WORK --rpx cemu-net-test.rpx --host cemu-guest-host [--clients PYTHON]
# PYTHON: one that has nintendoclients (MIT, used here only): the friends server. Without it that part is a server that never
# answers, and only the closing of a game meanwhile is tested.
import argparse
import base64
import hashlib
import http.server
import os
import shutil
import socket
import ssl
import subprocess
import sys
import threading
import urllib.parse

parser = argparse.ArgumentParser()
parser.add_argument("work")
parser.add_argument("--rpx", required=True)
parser.add_argument("--host", required=True)
parser.add_argument("--clients")
parser.add_argument("--mode", default="multicore")
args = parser.parse_args()
work = os.path.abspath(args.work)
shutil.rmtree(work, ignore_errors=True)
os.makedirs(work)
PASSWORD = bytes(range(1, 33)).hex()
PID = 1750000001


def password_hash(pid, password): # as a Wii U makes it
    return hashlib.sha256(pid.to_bytes(4, "little") + b"\x02\x65\x43\x46" + password.encode()).hexdigest()


def crc16(data): # a Mii's: 0 over all 96 bytes
    crc = 0
    for byte in data:
        for _ in range(8):
            crc = ((crc << 1) ^ 0x1021 if crc & 0x8000 else crc << 1) & 0xFFFF
        crc ^= byte
    return crc


mii = bytearray(96)
mii[0], mii[3] = 3, 0x10
mii[0x1A:0x22] = "Nine".encode("utf-16-le")
mii[94:] = crc16(mii).to_bytes(2, "big")


def openssl(*command, data=None):
    return subprocess.run(["openssl", *command], input=data, check=True, capture_output=True).stdout


def write(path, data):
    path = os.path.join(work, path)
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "wb") as f:
        f.write(data)
    return path


# ---- the files of a Wii U that does not exist
otp = bytearray(os.urandom(1024))
otp[0x88 * 4] = 0  # a private key below the curve's order
key = os.path.join(work, "key.pem")
openssl("genrsa", "-traditional", "-out", key, "2048")
certificate = os.path.join(work, "cert.pem")
# as the console's are: signed with SHA-1
openssl("req", "-x509", "-new", "-sha1", "-key", key, "-subj", "/CN=test-client", "-days", "30", "-out", certificate)
# the server's own: its name is checked, its issuer is not (as with Pretendo)
server_certificate = os.path.join(work, "server.pem")
openssl("req", "-x509", "-new", "-key", key, "-subj", "/CN=127.0.0.1", "-addext", "subjectAltName=IP:127.0.0.1", "-days", "30", "-out", server_certificate)
der = openssl("x509", "-in", certificate, "-outform", "der")
rsa = openssl("rsa", "-in", key, "-outform", "der", "-traditional")
rsa += bytes(-len(rsa) % 16)
encrypted = openssl("enc", "-aes-128-cbc", "-nopad", "-K", otp[0x120:0x130].hex(), "-iv", "00" * 16, data=rsa)
content = "dump/Wii U/mlc/sys/title/0005001b/10054000/content/"
source = open(os.path.join(os.path.dirname(os.path.abspath(__file__)), "../../../src/Cafe/IOSU/legacy/iosu_crypto.cpp")).read()
names = sorted({line for line in source.split('"') if line.startswith(("ccerts/", "scerts/")) and "/" in line and "." in line})
for name in names:
    write(content + name.upper().replace("CCERTS/", "ccerts/").replace("SCERTS/", "scerts/"), encrypted if name.endswith(".aes") else der)
write("dump/console/OTP.BIN", bytes(otp))
seeprom = bytearray(os.urandom(512))
seeprom[0xAC * 2:0xAC * 2 + 24] = b"FEH".ljust(8, b"\0") + b"10\r\n\r\n0000001".ljust(16, b"\0") # the line breaks of a damaged one
write("dump/console/seeprom.bin", bytes(seeprom))


def account(persistent, name, pid, linked=True):
    values = {"PersistentId": f"{persistent:08x}", "TransferableIdBase": "200000400000001", "Uuid": "00112233445566778899aabbccddeeff", "MiiData": "03" + "5a" * 95, "MiiName": "0054" + "0000" * 10,
              "AccountId": name if linked else "", "BirthYear": "7d0", "BirthMonth": "1", "BirthDay": "1", "Gender": "0", "EmailAddress": "", "Country": "4e", "SimpleAddressId": "4e010000",
              "PrincipalId": f"{pid:x}", "IsPasswordCacheEnabled": "1" if linked else "0", "AccountPasswordCache": PASSWORD if linked else "00" * 32}
    return ("AccountInstance_20120705\n" + "".join(f"{k}={v}\n" for k, v in values.items())).encode()


write("dump/Wii U/mlc/usr/save/system/act/80000002/account.dat", account(0x80000002, "someone-else", 1750000009))
write("dump/Wii U/mlc/usr/save/system/act/80000001/account.dat", account(0x80000001, "test-player", 1750000001))
write("dump/Wii U/mlc/usr/title/00050000/101000aa/content/otp.bin", b"a game's own file")  # not looked into
write("wrong/otp.bin", bytes(1000))
write("wrong/80000001/account.dat", account(0x80000001, "", 0, linked=False))

# ---- the account server
asked, problems = [], []


class Server(http.server.BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def log_message(self, *_):
        pass

    def answer(self, text, code=200):
        data = text if isinstance(text, bytes) else text.encode()
        self.send_response(code)
        self.send_header("Content-Length", str(len(data)))
        self.end_headers()
        self.wfile.write(data)

    def need(self, ok, what):
        if not ok:
            problems.append(what)

    def do_POST(self):
        body = self.rfile.read(int(self.headers.get("Content-Length", 0))).decode()
        asked.append(self.path)
        if self.path == "/v1/api/oauth20/access_token/generate":
            if self.server.refuses:
                return self.answer("<errors><error><code>0106</code><message>Invalid account ID or password</message></error></errors>", 400)
            form = urllib.parse.parse_qs(body)
            if self.server.accounts:
                name = form.get("user_id", [""])[0].lower()
                pid = self.server.accounts.get(name)
                self.need(pid is not None and form.get("password_type") == ["hash"], "the typed login's form")
                if name == "deleted":
                    return self.answer("<errors><error><code>0112</code><message>deleted</message></error></errors>", 400)
                if name == "odd":
                    return self.answer("<errors><error><code>1600</code><message>Unable to process request</message></error></errors>", 400)
                if form.get("password") != [password_hash(pid, "Right-1")]:
                    return self.answer("<errors><error><code>0106</code><message>Invalid account ID or password</message></error></errors>", 400)
            else:
                self.need(form.get("user_id") == ["test-player"] and form.get("password") == [PASSWORD] and form.get("password_type") == ["hash"], "the login's form")
            shown = base64.b64decode(self.headers.get("X-Nintendo-Device-Cert", ""))
            self.need(len(shown) == 384 and f"NG{otp[0x87 * 4:0x88 * 4].hex()}".encode() in shown, "the device's certificate")
            self.need(self.headers.get("X-Nintendo-Device-ID") == str(int.from_bytes(otp[0x87 * 4:0x88 * 4], "big")), "the device's id")
            self.need(self.headers.get("X-Nintendo-Serial-Number") == "FEH100000001", "the serial number")
            return self.answer("<OAuth20><access_token><token>access-token</token><refresh_token>r</refresh_token><expires_in>3600</expires_in></access_token></OAuth20>")
        if self.path == "/certificate":
            peer = self.connection.getpeercert(binary_form=True)
            return self.answer(body + (" test-client" if peer == der else " nobody"))
        self.answer("", 404)

    def do_GET(self):
        asked.append(self.path)
        if self.path == "/large":
            return self.answer(bytes(300000))
        query = urllib.parse.parse_qs(urllib.parse.urlparse(self.path).query)
        if self.path.startswith("/v1/api/admin/mapped_ids"): # asked before the login, so without a token
            self.need(self.headers.get("Authorization") is None and self.headers.get("X-Nintendo-Client-ID") and query.get("input_type") == ["user_id"] and query.get("output_type") == ["pid"], "the lookup of an id")
            name = query["input"][0].lower()
            if name == "busy":
                return self.answer("Too many requests", 429)
            if name == "garbage":
                return self.answer("<not xml")
            return self.answer(f"<?xml version='1.0'?><mapped_ids><mapped_id><in_id>{name}</in_id><out_id>{self.server.accounts.get(name, '')}</out_id></mapped_id></mapped_ids>")
        self.need(self.headers.get("Authorization") == "Bearer access-token", "the access token")
        if self.path == "/v1/api/people/@me/profile":
            return self.answer(f"<person><birth_date>1999-12-31</birth_date><country>PL</country><gender>M</gender><pid>{PID}</pid><email><address>nobody@example.com&#10;Country=1</address></email><mii><data>{base64.b64encode(mii).decode()}</data><name>Nine</name></mii><region>1627455488</region><user_id>Test-Player</user_id></person>")
        if self.path.startswith("/v1/api/provider/service_token/@me"):
            return self.answer(f"<service_token><token>service-token-{query['client_id'][0]}</token></service_token>")
        server = query.get("game_server_id", [""])[0]
        if server == "00000BAD":
            return self.answer("<errors><error><code>1021</code><message>The requested game server was not found.</message></error></errors>", 400)
        token = "friends-token" if server == "00003200" else f"nex-token-{server}"
        self.answer(f"<nex_token><host>127.0.0.1</host><nex_password>nexpassword</nex_password><pid>1750000001</pid><port>{self.server.friends}</port><token>{token}</token></nex_token>")


def serve(refuses=False, accounts=None):
    server = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Server)
    tls = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    tls.set_ciphers("DEFAULT:@SECLEVEL=0")
    tls.load_cert_chain(server_certificate, key)
    tls.verify_mode = ssl.CERT_OPTIONAL
    tls.load_verify_locations(certificate)
    server.refuses = refuses
    server.accounts = accounts or {}
    server.friends = 1
    server.socket = tls.wrap_socket(server.socket, server_side=True, do_handshake_on_connect=False)
    threading.Thread(target=server.serve_forever, daemon=True).start()
    return server


def run(name, server, *arguments, files=""):
    folder = os.path.join(work, name)
    os.makedirs(os.path.join(folder, "config"))
    url = f"https://127.0.0.1:{server.server_address[1]}"
    with open(os.path.join(folder, "config", "network_services.xml"), "w") as f:
        f.write(f'<?xml version="1.0"?><content><networkname>Test</networkname><disablesslverification>1</disablesslverification><urls>' + "".join(f"<{k}>{url}</{k}>" for k in ("act", "ecs", "nus", "ias", "ccsu", "ccs", "idbe", "boss", "tagaya", "olv")) + "</urls></content>")
    out = os.path.join(folder, "out.txt")
    result = subprocess.run([args.host, "--rpx", args.rpx, "--mode", args.mode, "--work", folder, "--out", out, "--timeout", "60", "--online-from", os.path.join(work, files), "--args", " ".join(["online", str(server.server_address[1]), *arguments])], capture_output=True, text=True, errors="replace")
    log = result.stdout + result.stderr
    with open(os.path.join(folder, "run.log"), "w") as f:
        f.write(log)
    lines = [l for l in log.splitlines() if l.startswith("online files:") or "cemu-guest-test: " in l]
    print("\n".join(lines))
    end = [l for l in lines if "end checks" in l]
    ok = result.returncode == 0 and end and " failed 0 " in end[0]
    print(f"{name}: {'ok' if ok else 'FAILED (exit %d, %s)' % (result.returncode, folder)}", flush=True)
    return ok


ok = True
# a friends server that never answers, and a game closed meanwhile
silent = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
silent.bind(("127.0.0.1", 0))
server = serve()
server.friends = silent.getsockname()[1]
ok &= run("closed early", server, "early")
ok &= bool(asked)
ok &= run("refused", serve(refuses=True), "refused")
# signed in with an id and a password, in place of an account.dat (the folder "no-account")
shutil.copytree(os.path.join(work, "dump"), os.path.join(work, "no-account", "dump"), ignore=shutil.ignore_patterns("account.dat"))
ok &= run("typed", serve(accounts={"test-player": PID, "deleted": 1750000003, "odd": 1750000004}), "typed", files="no-account")
if args.clients:
    friends = subprocess.Popen([args.clients, os.path.join(os.path.dirname(os.path.abspath(__file__)), "friends-server.py")], stdout=subprocess.PIPE, text=True)
    server.friends = int(friends.stdout.readline())
    try:
        ok &= run("friends", server)
    finally:
        friends.terminate()
else:
    print("friends: skipped (--clients)")
for problem in sorted(set(problems)):
    print("the server was sent something wrong:", problem)
print("online test:", "passed" if ok and not problems else "FAILED")
sys.exit(0 if ok and not problems else 1)
