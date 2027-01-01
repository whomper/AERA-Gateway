# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright (C) 2026 AERA | Erez Yaary
"""fakesignal: a stand-in for signal-cli's JSON-RPC daemon on a Unix socket, for chatgate's tests. Canned contacts
and groups made up for the purpose (no real name, number or traffic); every call is recorded in .calls; push() sends
a receive notification as signal-cli would."""

import base64
import json
import os
import socket
import threading
import time


class FakeSignal:
    ME = "+15550100000"
    ME_ID = "00000000-0000-4000-8000-000000000001"
    ANN = "00000000-0000-4000-8000-0000000000a1"
    BEN = "00000000-0000-4000-8000-0000000000b2"
    GROUP = "R3JvdXBJZEZha2U="

    def __init__(self, path, linked=False):
        self.path = path
        self.accounts = [{"number": self.ME, "aci": self.ME_ID}] if linked else []
        self.calls = []
        self.send_result = None            # None: a success
        self.scan = threading.Event()
        self.scan_wait = 0.5               # how long finishLink waits for a scan before timing out
        self.links = 0
        self.picture = b""
        self.avatars = {}                  # a contact's uuid or a group's id -> the avatar's bytes (none: no avatar)
        self.avatar_rpc = True             # False: a signal-cli with no getAvatar (error -32601)
        self.contacts = [
            {"number": "+15550100001", "uuid": self.ANN, "name": "Ann Example", "isBlocked": False},
            {"number": "+15550100002", "uuid": self.BEN, "name": "Ben Example", "isBlocked": False},
            {"number": "+15550100003", "uuid": "00000000-0000-4000-8000-0000000000c3", "name": "Blocked",
             "isBlocked": True},
            {"number": self.ME, "uuid": self.ME_ID, "name": "", "isBlocked": False}]
        self.groups = [{"id": self.GROUP, "name": "Family Example", "isMember": True, "isBlocked": False,
                        "permissionSendMessage": "EVERY_MEMBER", "admins": []}]
        self.conn = None
        self.lock = threading.Lock()
        self.srv = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        if os.path.exists(path):
            os.remove(path)
        self.srv.bind(path)
        self.srv.listen(4)
        self.alive = True
        threading.Thread(target=self.accept, daemon=True).start()

    def stop(self):
        self.alive = False
        try:
            self.srv.close()
        except OSError:
            pass
        if self.conn:
            try:
                self.conn.shutdown(socket.SHUT_RDWR)
                self.conn.close()
            except OSError:
                pass
        try:
            os.remove(self.path)
        except OSError:
            pass

    def accept(self):
        while self.alive:
            try:
                c, _ = self.srv.accept()
            except OSError:
                return
            self.conn = c
            threading.Thread(target=self.serve, args=(c,), daemon=True).start()

    def serve(self, c):
        buf = b""
        while True:
            try:
                data = c.recv(65536)
            except OSError:
                return
            if not data:
                return
            buf += data
            while b"\n" in buf:
                line, buf = buf.split(b"\n", 1)
                if line.strip():
                    threading.Thread(target=self.answer, args=(c, json.loads(line)), daemon=True).start()

    def reply(self, c, msg):
        with self.lock:
            try:
                c.sendall((json.dumps(msg) + "\n").encode())
            except OSError:
                pass

    def answer(self, c, req):
        method, params = req["method"], req.get("params") or {}
        self.calls.append((method, params))
        try:
            result = getattr(self, "m_" + method)(params)
        except (KeyError, AttributeError):          # (a method this fake does not have)
            self.reply(c, {"jsonrpc": "2.0", "id": req["id"], "error": {"code": -32601, "message": "no such method"}})
            return
        except RuntimeError as e:
            self.reply(c, {"jsonrpc": "2.0", "id": req["id"], "error": {"code": -1, "message": str(e)}})
            return
        self.reply(c, {"jsonrpc": "2.0", "id": req["id"], "result": result})

    def push(self, envelope):
        self.reply(self.conn, {"jsonrpc": "2.0", "method": "receive",
                               "params": {"account": self.ME, "envelope": envelope}})

    def exception(self, kind, message="failed"):
        """signal-cli's report of a failure in its receiving: {"exception": {"message", "type"}}"""
        self.reply(self.conn, {"jsonrpc": "2.0", "method": "receive",
                               "params": {"account": self.ME, "exception": {"message": message, "type": kind}}})

    def called(self, method):
        return [p for m, p in self.calls if m == method]

    # ------------------------------------------------------------ the methods

    def m_listAccounts(self, p):
        return self.accounts

    def m_startLink(self, p):
        self.links += 1
        return {"deviceLinkUri": "sgnl://linkdevice?uuid=EXAMPLE-FAKE&pub_key=EXAMPLE-FAKE-%d" % self.links}

    def m_finishLink(self, p):
        if not self.scan.wait(self.scan_wait):
            raise RuntimeError("Link request timed out, please try again.")
        self.accounts = [{"number": self.ME, "aci": self.ME_ID}]
        return {"number": self.ME}

    def m_listContacts(self, p):
        return self.contacts

    def m_listGroups(self, p):
        return self.groups

    def m_send(self, p):
        if self.send_result is not None:
            return self.send_result
        return {"timestamp": int(time.time() * 1000) + len(self.calls), "results": [{"type": "SUCCESS"}]}

    def m_sendReceipt(self, p):
        return {"timestamp": 1}

    def m_getAttachment(self, p):
        if not self.picture:
            raise RuntimeError("Could not find attachment")
        return {"data": base64.b64encode(self.picture).decode()}

    def m_getAvatar(self, p):
        """signal-cli's getAvatar [K, unverified: the name and parameters are the Gateway's guess]: base64 data, or an
        error when the contact, profile or group has no avatar"""
        if not self.avatar_rpc:
            raise KeyError("getAvatar")
        who = p.get("groupId") or p.get("profile") or p.get("contact")
        data = self.avatars.get(who)
        if not data:
            raise RuntimeError("No avatar found")
        return {"data": base64.b64encode(data).decode()}

    def m_deleteLocalAccountData(self, p):
        self.accounts = []
        return {}

    def m_sendSyncRequest(self, p):
        return {}
