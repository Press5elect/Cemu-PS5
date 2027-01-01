#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Press5elect
# Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
#
# Cemu-PS5 - a friends server with two made-up friends, for run-online-test.py. Prints its port. Needs nintendoclients.
import secrets
import socket

import anyio
from nintendo.nex import authentication, common, friends, kerberos, rmc, secure, settings

PLAYER, SERVER, PASSWORD = 1750000001, 2, b"nexpassword"


def free_port():
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as s:
        s.bind(("127.0.0.1", 0))
        return s.getsockname()[1]


config = settings.load("friends")
config.configure("ridfebb9", 10100)
login_port, secure_port = free_port(), free_port()
server_key = secrets.token_bytes(16)
session_keys = {}


def ticket():
    inner = kerberos.ServerTicket()
    inner.timestamp, inner.source, inner.session_key = common.DateTime.now(), PLAYER, secrets.token_bytes(16)
    outer = kerberos.ClientTicket()
    outer.session_key, outer.target, outer.internal = inner.session_key, SERVER, inner.encrypt(server_key, config)
    return outer.encrypt(kerberos.KeyDerivationOld().derive_key(PASSWORD, PLAYER), config)


class NintendoLoginData(common.Structure):  # what the console signs in with
    def check_required(self, settings, version):
        pass

    def load(self, stream, version):
        self.token = stream.string()

    def save(self, stream, version):
        stream.string(self.token)


common.DataHolder.register(NintendoLoginData, "NintendoLoginData")


class Login(authentication.AuthenticationServer):
    async def login(self, client, username):
        assert username == str(PLAYER)
        answer = rmc.RMCResponse()
        answer.result = common.Result.success()
        answer.pid, answer.ticket = PLAYER, ticket()
        answer.connection_data = authentication.RVConnectionData()
        answer.connection_data.main_station = common.StationURL.parse(f"prudps:/address=127.0.0.1;port={secure_port};CID=1;PID={SERVER};sid=1;stream=10;type=2")
        answer.server_name = "test"
        return answer

    async def request_ticket(self, client, source, target):
        answer = rmc.RMCResponse()
        answer.result, answer.ticket = common.Result.success(), ticket()
        return answer


class Secure(secure.SecureConnectionServer):
    async def register_ex(self, client, urls, login_data):
        assert login_data.token == "friends-token"
        answer = rmc.RMCResponse()
        answer.result, answer.connection_id, answer.public_station = common.Result.success(), 1, urls[0]
        return answer


def friend(pid, name):
    info = friends.FriendInfo()
    info.nna_info.principal_info.pid, info.nna_info.principal_info.nnid = pid, name
    mii = info.nna_info.principal_info.mii
    mii.name, mii.data = name, bytes(96)
    info.comment.unk, info.comment.text, info.comment.changed = 0, "", common.DateTime(0)
    info.befriended = info.last_online = common.DateTime.now()
    info.unk = 0
    return info


class Friends(friends.FriendsServerV2):
    async def update_and_get_all_information(self, client, nna_info, presence, birthday):
        assert nna_info.principal_info.nnid == "test-player"
        answer = rmc.RMCResponse()
        answer.principal_preference = friends.PrincipalPreference()
        answer.principal_preference.show_online_status = answer.principal_preference.show_current_title = True
        answer.principal_preference.block_friend_requests = False
        answer.comment = friends.Comment()
        answer.comment.unk, answer.comment.text, answer.comment.changed = 0, "hello", common.DateTime(0)
        answer.friends = [friend(1750000002, "friend-one"), friend(1750000003, "friend-two")]
        answer.sent_requests = answer.received_requests = answer.blacklist = answer.notifications = []
        answer.unk1 = answer.unk2 = False
        return answer

    async def update_presence(self, client, presence):
        pass


async def main():
    async with rmc.serve(config, [Login()], "127.0.0.1", login_port, 1):
        async with rmc.serve(config, [Secure(), Friends()], "127.0.0.1", secure_port, 1, key=server_key):
            print(login_port, flush=True)
            await anyio.sleep_forever()


anyio.run(main)
