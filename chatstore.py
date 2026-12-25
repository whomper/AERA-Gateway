# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright (C) 2026 AERA | Erez Yaary
"""chatstore: the message store of EChat's Signal network (EChat's docs/GATEWAY-SIGNAL.md 8). signal-cli keeps no
history for a linked device, so the Gateway keeps its own from the moment of the link: SQLite in the service's own
folder (0700, the file 0600), the last 10000 messages, the row numbers being the message ids of the wire.

Nothing of Signal's is an id on the wire: a chat is "c" + its row, a message its row. The store holds the numbers,
names and UUIDs it needs to talk to signal-cli (plain text, as the spec says: the owner accepts it); it is never
logged. Standard library only."""

import os
import sqlite3
import threading

KEEP = 10000                         # messages kept, the oldest go first

SCHEMA = """
create table if not exists chats (
  id integer primary key, key text unique not null, kind text not null, title text not null default '',
  group_id text, flags text not null default '', last_time integer not null default 0,
  preview text not null default '', unread integer not null default 0, hidden integer not null default 0);
create table if not exists messages (
  id integer primary key autoincrement, chat integer not null, ts integer not null, author text not null,
  name text not null default '', out integer not null default 0, text text not null default '',
  kind text not null default 'T', extra text not null default '', att text not null default '',
  reply integer not null default 0, edited integer not null default 0, read integer not null default 0,
  expires integer not null default 0, quote_text text not null default '');
create unique index if not exists msg_ident on messages(chat, author, ts, att);
create index if not exists msg_chat on messages(chat, id);
create table if not exists meta (k text primary key, v text);
"""


class Store:
    def __init__(self, folder, name="messages.db"):
        os.makedirs(folder, exist_ok=True)
        try:
            os.chmod(folder, 0o700)
        except OSError:
            pass
        self.path = os.path.join(folder, name)
        fd = os.open(self.path, os.O_RDWR | os.O_CREAT, 0o600)
        os.close(fd)
        self.db = sqlite3.connect(self.path, check_same_thread=False, isolation_level=None)
        self.db.row_factory = sqlite3.Row
        self.lock = threading.RLock()
        self.db.executescript(SCHEMA)

    def q(self, sql, *args):
        with self.lock:
            return self.db.execute(sql, args)

    def get(self, k, default=None):
        r = self.q("select v from meta where k=?", k).fetchone()
        return r["v"] if r else default

    def put(self, k, v):
        self.q("insert into meta(k,v) values(?,?) on conflict(k) do update set v=excluded.v", k, v)

    # ------------------------------------------------------------ chats

    def chat_by_key(self, key):
        return self.q("select * from chats where key=?", key).fetchone()

    def chat(self, cid):
        return self.q("select * from chats where id=?", cid).fetchone()

    def ensure_chat(self, key, kind, title="", group_id=None):
        """the chat for key (a contact's uuid or number, or a group's id), made at its first message"""
        with self.lock:
            r = self.chat_by_key(key)
            if r is None:
                self.q("insert into chats(key,kind,title,group_id) values(?,?,?,?)", key, kind, title, group_id)
                return self.chat_by_key(key)
            if title and title != r["title"]:
                self.q("update chats set title=? where id=?", title, r["id"])
                return self.chat(r["id"])
            return r

    def set_flags(self, cid, flags, hidden=0):
        self.q("update chats set flags=?, hidden=? where id=?", flags, hidden, cid)

    def list_chats(self):
        """(rows in the order of the list: pinned first, then newest activity, those without messages last by name)"""
        rows = self.q("select * from chats where hidden=0").fetchall()
        return sorted(rows, key=lambda r: ("P" not in r["flags"], r["last_time"] == 0,
                                           -r["last_time"], r["title"].lower()))

    def drop_chat(self, cid):
        self.q("delete from messages where chat=?", cid)
        self.q("delete from chats where id=?", cid)

    # ------------------------------------------------------------ messages

    def add(self, cid, ts, author, name, out, text, kind="T", extra="", att="", reply=0, expires=0, read=0):
        """(the new message's id, True), or (the existing one's, False) for a message already there"""
        with self.lock:
            r = self.q("select id from messages where chat=? and author=? and ts=? and att=?",
                       cid, author, ts, att).fetchone()
            if r:
                return r["id"], False
            cur = self.q("insert into messages(chat,ts,author,name,out,text,kind,extra,att,reply,expires,read) "
                         "values(?,?,?,?,?,?,?,?,?,?,?,?)", cid, ts, author, name, int(out), text, kind, extra, att,
                         reply, expires, read)
            mid = cur.lastrowid
            self.q("delete from messages where id <= (select max(id) from messages) - ?", KEEP)
            return mid, True

    def message(self, mid):
        return self.q("select * from messages where id=?", mid).fetchone()

    def find(self, cid, author, ts):
        """the first message of that author at that time in the chat (Signal's own identity: author and ms)"""
        return self.q("select * from messages where chat=? and author=? and ts=? order by id", cid, author, ts).fetchone()

    def find_out(self, ts):
        return self.q("select * from messages where out=1 and ts=? order by id", ts).fetchall()

    def page(self, cid, before, n):
        """up to n messages older than id before (0: the newest), oldest first"""
        if before:
            rows = self.q("select * from messages where chat=? and id<? order by id desc limit ?", cid, before, n)
        else:
            rows = self.q("select * from messages where chat=? order by id desc limit ?", cid, n)
        return list(reversed(rows.fetchall()))

    def after(self, cid, after, n):
        return self.q("select * from messages where chat=? and id>? order by id limit ?", cid, after, n).fetchall()

    def last(self, cid):
        return self.q("select * from messages where chat=? order by id desc limit 1", cid).fetchone()

    def refresh_chat(self, cid):
        """the row's time, preview and unread from what the chat holds now"""
        with self.lock:
            m = self.last(cid)
            unread = self.q("select count(*) c from messages where chat=? and out=0 and read=0 and kind!='S'",
                            cid).fetchone()["c"]
            if m is None:
                self.q("update chats set last_time=0, preview='', unread=0 where id=?", cid)
            else:
                label = m["text"] or m["extra"] or "Photo"
                self.q("update chats set last_time=?, preview=?, unread=? where id=?", m["ts"] // 1000,
                       label, min(unread, 999), cid)
            return self.chat(cid)

    def mark_read(self, cid, upto):
        """incoming messages up to id upto read: the (author, ts) pairs that changed"""
        with self.lock:
            rows = self.q("select author, ts from messages where chat=? and out=0 and read=0 and id<=?",
                          cid, upto).fetchall()
            self.q("update messages set read=1 where chat=? and out=0 and read=0 and id<=?", cid, upto)
        return [(r["author"], r["ts"]) for r in rows]

    def mark_read_ts(self, cid, author, ts):
        self.q("update messages set read=1 where chat=? and author=? and ts=? and out=0", cid, author, ts)

    def mark_out_read(self, mid):
        """an outgoing message read by the other side: True when it was not before"""
        with self.lock:
            m = self.message(mid)
            if not m or m["read"]:
                return False
            self.q("update messages set read=1 where id=?", mid)
            return True

    def edit(self, mid, text):
        self.q("update messages set text=?, edited=1 where id=?", text, mid)

    def delete(self, mid):
        self.q("delete from messages where id=?", mid)

    def expired(self, now):
        return self.q("select * from messages where expires>0 and expires<=?", int(now * 1000)).fetchall()

    def wipe(self):
        """everything of the account: chats, messages, the meta (a SIGNOUT)"""
        with self.lock:
            for t in ("messages", "chats", "meta"):
                self.q("delete from " + t)
            self.db.execute("vacuum")
