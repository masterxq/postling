#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 masterxq
# SPDX-License-Identifier: GPL-3.0-or-later
"""
Writes a large Postling database for performance measurements, as the
service would have stored it after a long time of synchronisation: two
accounts, 30 folders, conversations across inbox and sent, flags, texts and
previews for the last TEXT_DAYS days, attachments (some of them on the
device), inline pictures, and a filled search index.

    gendb.py --out DIR [--inbox 50000] [--scale 1.0] [--seed 1]

DIR gets data/postling/mail.db (XDG_DATA_HOME=DIR/data), the attachment
files under cache/postling/parts (XDG_CACHE_HOME=DIR/cache), and perf-ids.txt
with the rows the measurement opens. Only the Python standard library is
needed (SQLite >= 3.43 for contentless_delete).

The schema is the one of src/common/schema.cpp, read from there when the
source tree is next to this script, otherwise the copy below.
"""

import argparse
import os
import random
import re
import sqlite3
import sys
import time

SCHEMA_VERSION = 1

SCHEMA_COPY = r"""
CREATE TABLE meta (
    key TEXT PRIMARY KEY NOT NULL,
    value
) WITHOUT ROWID;
CREATE TABLE account (
    id INTEGER PRIMARY KEY AUTOINCREMENT,
    koa_id TEXT NOT NULL UNIQUE,
    email TEXT NOT NULL,
    position INTEGER NOT NULL DEFAULT 0,
    state INTEGER NOT NULL DEFAULT 0,
    error TEXT,
    last_sync INTEGER
);
CREATE TABLE folder (
    id INTEGER PRIMARY KEY AUTOINCREMENT,
    account INTEGER NOT NULL REFERENCES account(id) ON DELETE CASCADE,
    path TEXT NOT NULL,
    name TEXT NOT NULL,
    delimiter TEXT,
    role INTEGER NOT NULL DEFAULT 0,
    selectable INTEGER NOT NULL DEFAULT 1,
    subscribed INTEGER NOT NULL DEFAULT 1,
    sync INTEGER NOT NULL DEFAULT 1,
    notify INTEGER NOT NULL DEFAULT 0,
    uidvalidity INTEGER,
    uidnext INTEGER,
    highestmodseq INTEGER,
    backfill INTEGER,
    total INTEGER NOT NULL DEFAULT 0,
    unread INTEGER NOT NULL DEFAULT 0,
    last_sync INTEGER,
    UNIQUE (account, path)
);
CREATE TABLE message (
    id INTEGER PRIMARY KEY AUTOINCREMENT,
    folder INTEGER NOT NULL REFERENCES folder(id) ON DELETE CASCADE,
    uid INTEGER,
    thread INTEGER NOT NULL,
    message_id TEXT,
    in_reply_to TEXT,
    refs TEXT,
    subject TEXT NOT NULL DEFAULT '',
    sender_name TEXT NOT NULL DEFAULT '',
    sender_address TEXT NOT NULL DEFAULT '',
    recipients TEXT NOT NULL DEFAULT '',
    cc TEXT NOT NULL DEFAULT '',
    bcc TEXT NOT NULL DEFAULT '',
    reply_to TEXT NOT NULL DEFAULT '',
    list_unsubscribe TEXT,
    date INTEGER NOT NULL DEFAULT 0,
    received INTEGER NOT NULL DEFAULT 0,
    size INTEGER NOT NULL DEFAULT 0,
    flags INTEGER NOT NULL DEFAULT 0,
    attachments INTEGER NOT NULL DEFAULT 0,
    preview TEXT NOT NULL DEFAULT '',
    body_state INTEGER NOT NULL DEFAULT 0,
    pending INTEGER NOT NULL DEFAULT 0,
    notified INTEGER NOT NULL DEFAULT 0
);
CREATE UNIQUE INDEX message_uid ON message (folder, uid) WHERE uid IS NOT NULL;
CREATE INDEX message_date ON message (folder, date);
CREATE INDEX message_thread ON message (thread, date);
CREATE INDEX message_unread ON message (folder) WHERE flags & 1 = 0;
CREATE TABLE body (
    message INTEGER PRIMARY KEY REFERENCES message(id) ON DELETE CASCADE,
    plain TEXT,
    html TEXT,
    bytes INTEGER NOT NULL DEFAULT 0
);
CREATE TABLE part (
    message INTEGER NOT NULL REFERENCES message(id) ON DELETE CASCADE,
    part_id TEXT NOT NULL,
    type TEXT NOT NULL,
    name TEXT NOT NULL DEFAULT '',
    content_id TEXT,
    size INTEGER NOT NULL DEFAULT 0,
    encoding TEXT NOT NULL DEFAULT '',
    charset TEXT NOT NULL DEFAULT '',
    kind INTEGER NOT NULL DEFAULT 0,
    local INTEGER NOT NULL DEFAULT 0,
    PRIMARY KEY (message, part_id)
) WITHOUT ROWID;
CREATE TABLE raw (
    message INTEGER PRIMARY KEY REFERENCES message(id) ON DELETE CASCADE,
    data BLOB NOT NULL
);
CREATE TABLE thread_ref (
    account INTEGER NOT NULL REFERENCES account(id) ON DELETE CASCADE,
    message_id TEXT NOT NULL,
    thread INTEGER NOT NULL,
    PRIMARY KEY (account, message_id)
) WITHOUT ROWID;
CREATE TABLE operation (
    id INTEGER PRIMARY KEY AUTOINCREMENT,
    account INTEGER NOT NULL REFERENCES account(id) ON DELETE CASCADE,
    kind INTEGER NOT NULL,
    folder INTEGER NOT NULL,
    uid INTEGER,
    message INTEGER,
    arg INTEGER NOT NULL DEFAULT 0,
    text TEXT,
    created INTEGER NOT NULL,
    tries INTEGER NOT NULL DEFAULT 0,
    error TEXT
);
CREATE INDEX operation_account ON operation (account, id);
CREATE VIRTUAL TABLE search USING fts5 (
    subject, sender, recipients, body,
    content = '', contentless_delete = 1,
    tokenize = 'unicode61 remove_diacritics 2', prefix = '2 3'
);
CREATE TRIGGER message_gone AFTER DELETE ON message BEGIN
    DELETE FROM search WHERE rowid = old.id;
END;
INSERT INTO meta (key, value) VALUES ('thread', 0);
PRAGMA user_version = 1;
"""


def load_schema():
    here = os.path.dirname(os.path.abspath(__file__))
    cpp = os.path.join(here, "..", "..", "src", "common", "schema.cpp")
    if os.path.exists(cpp):
        text = open(cpp, encoding="utf-8").read()
        m = re.search(r'R"sql\((.*?)\)sql"', text, re.S)
        v = re.search(r"SchemaVersion\s*=\s*(\d+)", open(os.path.join(here, "..", "..", "src", "common", "schema.h"), encoding="utf-8").read())
        if m and v:
            if int(v.group(1)) != SCHEMA_VERSION:
                print(f"gendb: schema.h has version {v.group(1)}, this script knows {SCHEMA_VERSION}; check the columns", file=sys.stderr)
            return m.group(1), int(v.group(1))
    return SCHEMA_COPY, SCHEMA_VERSION


# Words: syllables combined, drawn with a Zipf distribution, so that the
# search index has common and rare terms as real text has.
SYL = ["ka", "re", "mo", "ti", "la", "sen", "ber", "an", "ul", "ro", "ne", "ve", "sta", "pri", "go", "lu", "dar", "mi",
       "tor", "el", "fa", "zu", "chen", "ger", "in", "ob", "pla", "kro", "un", "wa", "te", "sch", "ma", "lin", "ost", "er"]
COMMON = ("der die das und ist nicht wir ich sie mit für auf ein eine zu von den im the and to of you for is on that "
          "this with be are have we will can meeting project report invoice order update please thanks regards hello "
          "termin bericht rechnung angebot frage antwort heute morgen woche danke gruss bitte server release build "
          "kernel patch review telefon kamera akku update").split()
FIRST = ("Anna Bernd Clara David Elena Felix Greta Hannah Ivan Jana Karl Lena Martin Nina Oskar Paula Quentin Rosa "
         "Stefan Tina Uwe Vera Walter Xenia Yusuf Zoe Alex Ben Chris Dana Emil Frieda Georg Heike Ines Jonas Katrin "
         "Lukas Mia Noah Olga Peter Rita Sven Theo Ulla Viktor Wiebke").split()
LAST = ("Müller Schmidt Schneider Fischer Weber Meyer Wagner Becker Schulz Hoffmann Koch Richter Klein Wolf Schröder "
        "Neumann Schwarz Zimmermann Braun Krüger Hofmann Hartmann Lange Schmitt Werner Krause Meier Lehmann Smith "
        "Jones Brown Taylor Wilson Davies Evans Thomas Johnson Roberts Walker Wright Robinson Thompson White Hughes "
        "Edwards Green Hall Wood Harris Clarke").split()
DOMAINS = ["example.org", "example.com", "example.net", "mail.test", "corp.test", "uni.test", "verein.test"]


class Words:
    def __init__(self, rnd, size=6000):
        self.rnd = rnd
        words = list(COMMON)
        seen = set(words)
        while len(words) < size:
            w = "".join(rnd.choice(SYL) for _ in range(rnd.choice((1, 2, 2, 3, 3, 4))))
            if w not in seen:
                seen.add(w)
                words.append(w)
        self.words = words
        weights = [1.0 / (i + 1) for i in range(len(words))]
        acc, total = [], 0.0
        for w in weights:
            total += w
            acc.append(total)
        self.cum = acc

    def take(self, n):
        return self.rnd.choices(self.words, cum_weights=self.cum, k=n)

    def sentence(self, lo=5, hi=14):
        w = self.take(self.rnd.randint(lo, hi))
        w[0] = w[0].capitalize()
        return " ".join(w) + self.rnd.choice((".", ".", ".", "?", "!"))

    def text(self, chars):
        out, n = [], 0
        while n < chars:
            para = " ".join(self.sentence() for _ in range(self.rnd.randint(2, 6)))
            out.append(para)
            n += len(para) + 2
        return "\n\n".join(out)


def html_of(plain, words, rnd, cids):
    # A newsletter-like page: tables, styles, a few links and pictures.
    parts = ["<html><head><meta charset=\"utf-8\"><style>td{padding:8px;font-family:Arial} .btn{background:#2a7ae2;color:#fff}"
             " h1{font-size:22px}</style></head><body><table width=\"600\" align=\"center\" cellpadding=\"0\" cellspacing=\"0\">"]
    parts.append("<tr><td><h1>%s</h1></td></tr>" % words.sentence(3, 7))
    for cid in cids:
        parts.append("<tr><td><img src=\"cid:%s\" width=\"560\" alt=\"\"></td></tr>" % cid)
    for para in plain.split("\n\n"):
        parts.append("<tr><td><p>%s</p></td></tr>" % para)
        if rnd.random() < 0.3:
            parts.append("<tr><td><a class=\"btn\" href=\"https://%s/%s\">%s</a></td></tr>"
                         % (rnd.choice(DOMAINS), "/".join(words.take(3)), words.sentence(2, 4)))
    parts.append("<tr><td style=\"font-size:11px;color:#888\">%s <a href=\"https://example.org/unsubscribe\">Abmelden</a></td></tr>"
                 % words.sentence(10, 20))
    parts.append("</table></body></html>")
    return "".join(parts)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--out", required=True, help="directory for data/, cache/ and perf-ids.txt")
    ap.add_argument("--inbox", type=int, default=50000, help="messages in the inbox of the first account")
    ap.add_argument("--scale", type=float, default=1.0, help="factor for all other folders")
    ap.add_argument("--text-days", type=int, default=90, help="texts are stored for this many days")
    ap.add_argument("--years", type=float, default=4.0, help="time span of the inbox")
    ap.add_argument("--local-files", type=int, default=1500, help="attachment files on the device (small dummies)")
    ap.add_argument("--seed", type=int, default=1)
    a = ap.parse_args()

    rnd = random.Random(a.seed)
    words = Words(rnd)
    now = int(time.time())
    text_from = now - a.text_days * 86400

    db_dir = os.path.join(a.out, "data", "postling")
    parts_dir = os.path.join(a.out, "cache", "postling", "parts")
    os.makedirs(db_dir, exist_ok=True)
    os.makedirs(parts_dir, exist_ok=True)
    path = os.path.join(db_dir, "mail.db")
    for suffix in ("", "-wal", "-shm"):
        if os.path.exists(path + suffix):
            os.remove(path + suffix)

    schema, version = load_schema()
    db = sqlite3.connect(path, isolation_level=None)
    db.execute("PRAGMA journal_mode = WAL")
    db.execute("PRAGMA synchronous = OFF")
    db.execute("PRAGMA foreign_keys = ON")
    db.executescript(schema)
    db.execute("BEGIN")

    # People: a few write often, most rarely.
    people = []
    for i in range(2500):
        f, l = rnd.choice(FIRST), rnd.choice(LAST)
        people.append((f + " " + l, "%s.%s%d@%s" % (f.lower(), l.lower(), i, rnd.choice(DOMAINS))))
    lists = [("Liste " + w.capitalize(), "%s-list@lists.test" % w) for w in words.words[200:240]]
    shops = [("Shop " + w.capitalize(), "noreply@%s.test" % w) for w in words.words[300:330]]
    pweights = [1.0 / (i + 1) ** 0.8 for i in range(len(people))]
    pcum, t = [], 0.0
    for w in pweights:
        t += w
        pcum.append(t)

    def person():
        return rnd.choices(people, cum_weights=pcum, k=1)[0]

    accounts = [(1, "perf-1", "ich@example.org", "Ich Selbst"), (2, "perf-2", "privat@example.net", "Ich Privat")]
    for acc_id, koa, email, _ in accounts:
        db.execute("INSERT INTO account (id, koa_id, email, position, state, last_sync) VALUES (?, ?, ?, ?, 0, ?)",
                   (acc_id, koa, email, acc_id, now))

    s = a.scale
    # (account, path, role, messages, style); style: personal, list, shop, sent, misc
    layout = [
        (1, "INBOX", 1, a.inbox, "personal"),
        (1, "Drafts", 2, int(20 * s), "misc"),
        (1, "Sent", 3, 0, "sent"),  # filled with the replies of the inbox conversations
        (1, "Archive", 4, int(8000 * s), "personal"),
        (1, "Junk", 5, int(300 * s), "shop"),
        (1, "Trash", 6, int(1500 * s), "misc"),
    ]
    for i in range(6):
        layout.append((1, "Lists/" + lists[i][0].split()[1], 0, int(1500 * s), "list:%d" % i))
    for name in ("Projekte", "Projekte/Kamera", "Projekte/Kernel", "Rechnungen", "Reisen", "Verein", "Familie", "Alt/2023"):
        layout.append((1, name, 0, int(200 * s), "personal"))
    layout += [
        (2, "INBOX", 1, int(8000 * s), "personal"),
        (2, "Drafts", 2, int(5 * s), "misc"),
        (2, "Sent", 3, 0, "sent"),
        (2, "Archive", 4, int(1000 * s), "personal"),
        (2, "Spam", 5, int(100 * s), "shop"),
        (2, "Trash", 6, int(200 * s), "misc"),
    ]
    for name in ("Shopping", "Bank", "Newsletter", "Freunde"):
        layout.append((2, name, 0, int(300 * s), "shop" if name in ("Shopping", "Newsletter") else "personal"))
    assert len(layout) == 30, len(layout)

    folder_ids = {}
    for acc, fpath, role, _, _ in layout:
        name = fpath.split("/")[-1]
        cur = db.execute("INSERT INTO folder (account, path, name, delimiter, role, uidvalidity, highestmodseq, backfill, last_sync)"
                         " VALUES (?, ?, ?, '/', ?, 1, 1, 1, ?)", (acc, fpath, name, role, now))
        folder_ids[(acc, fpath)] = cur.lastrowid
    sent_of = {1: folder_ids[(1, "Sent")], 2: folder_ids[(2, "Sent")]}

    thread_counter = [0]

    def new_thread():
        thread_counter[0] += 1
        return thread_counter[0]

    span = int(a.years * 365 * 86400)
    msgs = []  # dicts, inserted later in the order of a synchronisation

    def conv_size(style):
        r = rnd.random()
        if style.startswith("list"):
            return 1 if r < 0.35 else rnd.randint(2, 6) if r < 0.8 else rnd.randint(7, 40)
        if style in ("shop", "misc"):
            return 1
        return 1 if r < 0.6 else rnd.randint(2, 3) if r < 0.85 else rnd.randint(4, 10) if r < 0.97 else rnd.randint(11, 30)

    me = {acc: (nm, em) for acc, _, em, nm in accounts}
    mid_counter = [0]

    def message_id():
        mid_counter[0] += 1
        return "<perf.%d.%d@%s>" % (mid_counter[0], rnd.randint(0, 1 << 30), rnd.choice(DOMAINS))

    for acc, fpath, role, count, style in layout:
        if count <= 0:
            continue
        folder = folder_ids[(acc, fpath)]
        made = 0
        fspan = span if role in (1, 4, 0) else span // 4
        while made < count:
            n = min(conv_size(style), count - made)
            thread = new_thread()
            # Newer years hold more mail.
            start = now - int(fspan * (rnd.random() ** 1.3)) - 60
            if style.startswith("list"):
                sender_pool = lambda: person()
                lst = lists[int(style.split(":")[1])]
                subject = "[%s] %s" % (lst[0].split()[1], words.sentence(3, 8).rstrip(".?!"))
            elif style == "shop":
                shop = rnd.choice(shops)
                sender_pool = lambda shop=shop: shop
                subject = words.sentence(3, 7).rstrip(".?!")
            else:
                other = person()
                sender_pool = lambda other=other: other if rnd.random() < 0.7 else person()
                subject = words.sentence(2, 7).rstrip(".?!")
            date = start
            refs = []
            for k in range(n):
                if k:
                    date += int(rnd.expovariate(1.0 / (3 * 3600 if style.startswith("list") else 10 * 3600)))
                    date = min(date, now - 30)
                mine = style == "personal" and k > 0 and role == 1 and rnd.random() < 0.3
                sender = me[acc] if mine else sender_pool()
                mid = message_id()
                m = {
                    "folder": sent_of[acc] if mine else folder,
                    "account": acc,
                    "thread": thread,
                    "message_id": mid,
                    "in_reply_to": refs[-1] if refs else None,
                    "refs": " ".join(refs[-10:]) if refs else None,
                    "subject": ("Re: " if k else "") + subject,
                    "sender_name": sender[0],
                    "sender_address": sender[1],
                    "recipients": me[acc][1] if not mine else "%s <%s>" % person(),
                    "cc": "" if rnd.random() < 0.8 else ", ".join("%s <%s>" % person() for _ in range(rnd.randint(1, 4))),
                    "date": date,
                    "list_unsubscribe": "<https://example.org/unsubscribe>" if style.startswith(("list", "shop")) else None,
                    "style": style,
                }
                refs.append(mid)
                msgs.append(m)
                if not mine:
                    made += 1

    # Flags, size, texts, attachments
    for m in msgs:
        age = now - m["date"]
        seen = rnd.random() < (0.55 if age < 3 * 86400 else 0.85 if age < 30 * 86400 else 0.98)
        if m["folder"] in sent_of.values():
            seen = True
        flags = (1 if seen else 0)
        flags |= 2 if rnd.random() < 0.03 else 0
        flags |= 4 if rnd.random() < 0.1 else 0
        flags |= 8 if rnd.random() < 0.01 else 0
        m["flags"] = flags
        m["html_page"] = m["style"].startswith("shop") or (m["style"].startswith("list") and rnd.random() < 0.2) or rnd.random() < 0.1
        n_att = 0 if m["style"].startswith(("list", "shop")) else (rnd.choice((1, 1, 1, 2, 3)) if rnd.random() < 0.12 else 0)
        m["n_att"] = n_att
        m["inline"] = rnd.randint(1, 3) if m["html_page"] and rnd.random() < 0.3 else 0
        m["with_body"] = m["date"] >= text_from

    # The order of a synchronisation: per folder the newest block first,
    # then older blocks (backfill), folders taking turns.
    by_folder = {}
    for m in msgs:
        by_folder.setdefault(m["folder"], []).append(m)
    queues = []
    for folder, lst in by_folder.items():
        lst.sort(key=lambda m: m["date"])
        for uid, m in enumerate(lst, 1):
            m["uid"] = uid
        blocks = []
        newest = lst[-500:]
        blocks.append(newest)
        rest = lst[:-500]
        while rest:
            blocks.append(rest[-200:])
            rest = rest[:-200]
        queues.append(blocks)
    order = []
    while any(queues):
        for q in queues:
            if q:
                order.extend(q.pop(0))
        queues = [q for q in queues if q]

    ins_msg = ("INSERT INTO message (folder, uid, thread, message_id, in_reply_to, refs, subject, sender_name, sender_address,"
               " recipients, cc, list_unsubscribe, date, received, size, flags, attachments, preview, body_state, notified)"
               " VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, 1)")
    parts, bodies, search, refs_rows = [], [], [], []
    local_left = a.local_files
    att_types = [("application/pdf", "pdf"), ("image/jpeg", "jpg"), ("application/vnd.oasis.opendocument.text", "odt"),
                 ("application/zip", "zip"), ("text/calendar", "ics")]
    files = []
    for m in order:
        plain = html = None
        preview = ""
        if m["with_body"]:
            plain = words.text(rnd.randint(300, 4000))
            if m["refs"]:
                plain += "\n\n> " + words.text(rnd.randint(200, 1500)).replace("\n", "\n> ")
            preview = " ".join(plain.split())[:200]
        cids = ["img%d.%d@perf" % (i, mid_counter[0]) for i in range(m["inline"])]
        if m["with_body"] and m["html_page"]:
            html = html_of(plain, words, rnd, cids)
        size = 2000 + (len(plain) if plain else rnd.randint(500, 6000)) + (len(html) if html else 0) + m["n_att"] * 150000
        cur = db.execute(ins_msg, (m["folder"], m["uid"], m["thread"], m["message_id"], m["in_reply_to"], m["refs"], m["subject"],
                                   m["sender_name"], m["sender_address"], m["recipients"], m["cc"], m["list_unsubscribe"],
                                   m["date"], m["date"] + 5, size, m["flags"], m["n_att"], preview, 1 if m["with_body"] else 0))
        row = cur.lastrowid
        m["id"] = row
        refs_rows.append((m["account"], m["message_id"], m["thread"]))
        if m["html_page"]:
            parts.append((row, "1", "text/plain", "", None, 3000, "quoted-printable", "utf-8", 0, 0))
            parts.append((row, "2", "text/html", "", None, 20000, "quoted-printable", "utf-8", 1, 0))
        else:
            parts.append((row, "1", "text/plain", "", None, 3000, "quoted-printable", "utf-8", 0, 0))
        n = 3
        for cid in cids:
            name = "bild%d.png" % n
            local = 1 if m["with_body"] and local_left > 0 else 0
            parts.append((row, str(n), "image/png", name, cid, 30000, "base64", "", 2, local))
            if local:
                local_left -= 1
                files.append((row, str(n), name))
            n += 1
        for _ in range(m["n_att"]):
            typ, ext = rnd.choice(att_types)
            name = "%s.%s" % ("_".join(words.take(2)), ext)
            local = 1 if m["with_body"] and local_left > 0 and rnd.random() < 0.4 else 0
            parts.append((row, str(n), typ, name, None, rnd.randint(20000, 3000000), "base64", "", 3, local))
            if local:
                local_left -= 1
                files.append((row, str(n), name))
            n += 1
        if plain is not None:
            bodies.append((row, plain, html or "", len(plain) + len(html or "")))
        search.append((row, m["subject"], m["sender_name"] + " " + m["sender_address"], m["recipients"] + " " + m["cc"], plain or ""))
        if len(search) >= 2000:
            db.executemany("INSERT INTO search (rowid, subject, sender, recipients, body) VALUES (?, ?, ?, ?, ?)", search)
            search.clear()
    db.executemany("INSERT INTO search (rowid, subject, sender, recipients, body) VALUES (?, ?, ?, ?, ?)", search)
    db.executemany("INSERT INTO part (message, part_id, type, name, content_id, size, encoding, charset, kind, local)"
                   " VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?)", parts)
    db.executemany("INSERT INTO body (message, plain, html, bytes) VALUES (?, ?, ?, ?)", bodies)
    db.executemany("INSERT OR IGNORE INTO thread_ref (account, message_id, thread) VALUES (?, ?, ?)", refs_rows)
    db.execute("UPDATE meta SET value = ? WHERE key = 'thread'", (thread_counter[0],))
    db.execute("UPDATE folder SET total = (SELECT COUNT(*) FROM message m WHERE m.folder = folder.id),"
               " unread = (SELECT COUNT(*) FROM message m WHERE m.folder = folder.id AND m.flags & 1 = 0),"
               " uidnext = (SELECT COALESCE(MAX(uid), 0) + 1 FROM message m WHERE m.folder = folder.id)")
    db.execute("PRAGMA user_version = %d" % version)
    db.execute("COMMIT")

    # Attachment files on the device: the paths of Postling::partFile().
    for row, part_id, name in files:
        d = os.path.join(parts_dir, str(row), part_id)
        os.makedirs(d, exist_ok=True)
        with open(os.path.join(d, name), "wb") as f:
            f.write(os.urandom(2048))

    # Rows the measurement opens
    inbox = folder_ids[(1, "INBOX")]

    def pick(sql, args=(), n=8):
        return [r[0] for r in db.execute(sql, args).fetchmany(n)]

    plain_ids = pick("SELECT m.id FROM message m JOIN body b ON b.message = m.id WHERE m.folder = ? AND b.html = ''"
                     " AND m.attachments = 0 ORDER BY m.date DESC LIMIT 40", (inbox,), 40)[::5]
    html_ids = pick("SELECT m.id FROM message m JOIN body b ON b.message = m.id WHERE m.folder IN (SELECT id FROM folder WHERE account = 1)"
                    " AND b.html != '' AND NOT EXISTS (SELECT 1 FROM part p WHERE p.message = m.id AND p.kind = 2)"
                    " ORDER BY m.date DESC LIMIT 8", ())
    att_ids = pick("SELECT m.id FROM message m WHERE m.folder = ? AND m.attachments > 1 AND m.body_state = 1 ORDER BY m.date DESC", (inbox,), 4)
    thread = db.execute("SELECT thread, COUNT(*) c, MAX(subject) FROM message WHERE folder = ? GROUP BY thread ORDER BY c DESC LIMIT 1",
                        (inbox,)).fetchone()
    deep_thread = db.execute("SELECT m.thread, COUNT(*) c, MAX(m.subject) FROM message m WHERE m.folder = ? AND m.date > ?"
                             " GROUP BY m.thread HAVING c BETWEEN 4 AND 12 ORDER BY MAX(m.date) DESC LIMIT 1", (inbox, now - 30 * 86400)).fetchone()
    with open(os.path.join(a.out, "perf-ids.txt"), "w") as f:
        f.write("inbox=%d\n" % inbox)
        f.write("inbox2=%d\n" % folder_ids[(2, "INBOX")])
        f.write("archive=%d\n" % folder_ids[(1, "Archive")])
        f.write("list=%d\n" % folder_ids[(1, "Lists/" + lists[0][0].split()[1])])
        f.write("small=%d\n" % folder_ids[(1, "Projekte/Kamera")])
        f.write("trash=%d\n" % folder_ids[(1, "Trash")])
        f.write("plain=%s\n" % ",".join(map(str, plain_ids)))
        f.write("html=%s\n" % ",".join(map(str, html_ids)))
        f.write("attachments=%s\n" % ",".join(map(str, att_ids)))
        f.write("thread=%d\nthread_size=%d\n" % (thread[0], thread[1]))
        if deep_thread:
            f.write("thread2=%d\nthread2_size=%d\n" % (deep_thread[0], deep_thread[1]))
        f.write("account=1\naccount_email=%s\naccount_koa=perf-1\n" % accounts[0][2])
        f.write("text_days=%d\n" % a.text_days)
    total = db.execute("SELECT COUNT(*) FROM message").fetchone()[0]
    nb = db.execute("SELECT COUNT(*) FROM body").fetchone()[0]
    db.execute("PRAGMA wal_checkpoint(TRUNCATE)")
    db.close()
    print("gendb: %d messages (%d in the inbox), %d texts, %d attachment files, %.1f MB -> %s"
          % (total, len(by_folder.get(inbox, [])), nb, len(files), os.path.getsize(path) / 1e6, path))


if __name__ == "__main__":
    main()
