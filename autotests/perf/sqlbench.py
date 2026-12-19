#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 masterxq
# SPDX-License-Identifier: GPL-3.0-or-later
"""
Times the queries the application runs in its GUI thread, as written in
src/app, against a database made by gendb.py, with their query plans; then
the same as they were before an index and keyset paging instead of OFFSET
came in, on a copy of the database.

    sqlbench.py DIR [--plans] [--no-variants]
"""

import argparse
import os
import shutil
import sqlite3
import statistics
import sys
import time

COLS = "m.id, m.date, m.subject, m.sender_name, m.sender_address, m.preview, m.attachments, m.folder, f.name, m.thread, "
GROUP_COLS = ("(SELECT COUNT(*) FROM message x WHERE x.folder = m.folder AND x.thread = m.thread),"
              " (m.flags & ~3) | (SELECT MIN(x.flags & 1) | MAX(x.flags & 2) FROM message x WHERE x.folder = m.folder AND x.thread = m.thread)")
NEWEST = ("NOT EXISTS (SELECT 1 FROM message x WHERE x.folder = m.folder AND x.thread = m.thread"
          " AND (x.date > m.date OR (x.date = m.date AND x.id > m.id)))")
# The same condition as a row value: lets SQLite seek in (folder, thread, date).
NEWEST_RV = "NOT EXISTS (SELECT 1 FROM message x WHERE x.folder = m.folder AND x.thread = m.thread AND (x.date, x.id) > (m.date, m.id))"
ORDER = " ORDER BY m.date DESC, m.id DESC"


def list_sql(where, group=True, newest=NEWEST, keyset=False):
    sql = "SELECT " + COLS + (GROUP_COLS if group else "1, m.flags") + " FROM message m JOIN folder f ON f.id = m.folder"
    w = list(where)
    if group:
        w.append(newest)
    if keyset:
        w.append("(m.date, m.id) < (:kdate, :kid)")
    return sql + " WHERE " + " AND ".join(w) + ORDER + " LIMIT :limit" + ("" if keyset else " OFFSET :offset")


def fts(text):
    return " ".join('"%s"*' % w.replace('"', '""') for w in text.split())


def timed(db, sql, args, reps):
    times = []
    rows = 0
    for _ in range(reps):
        t = time.perf_counter()
        rows = len(db.execute(sql, args).fetchall())
        times.append((time.perf_counter() - t) * 1000)
    return statistics.median(times), max(times), rows


def plan(db, sql, args):
    return [r[3] for r in db.execute("EXPLAIN QUERY PLAN " + sql, args).fetchall()]


def queries(ids):
    inbox = int(ids["inbox"])
    thread = int(ids["thread"])
    q = []
    for off in (0, 1000, 5000, 10000, 20000):
        q.append(("Liste Posteingang, Threads, OFFSET %d" % off, list_sql(["m.folder = :folder"]), {"folder": inbox, "limit": 101, "offset": off}))
    for off in (0, 5000):
        q.append(("Liste Posteingang, ohne Threads, OFFSET %d" % off, list_sql(["m.folder = :folder"], group=False),
                  {"folder": inbox, "limit": 101, "offset": off}))
    q.append(("Liste Mailingliste, Threads, OFFSET 0", list_sql(["m.folder = :folder"]), {"folder": int(ids["list"]), "limit": 101, "offset": 0}))
    q.append(("Alle Posteingänge, Threads, OFFSET 0", list_sql(["f.role = 1"]), {"limit": 101, "offset": 0}))
    q.append(("Unterhaltung (thread = ?)", list_sql(["m.thread = :thread AND f.role NOT IN (5, 6)"], group=False), {"thread": thread, "limit": 101, "offset": 0}))
    for word in ("t", "te", "ter", "termin", "rechnung kernel"):
        q.append(("Suche '%s' im Posteingang" % word,
                  list_sql(["m.folder = :folder", "m.id IN (SELECT rowid FROM search WHERE search MATCH :q)"], group=False),
                  {"folder": inbox, "q": fts(word), "limit": 101, "offset": 0}))
    q.append(("Suche 'te' überall (Alle Posteingänge)", list_sql(["m.id IN (SELECT rowid FROM search WHERE search MATCH :q)"], group=False),
              {"q": fts("te"), "limit": 101, "offset": 0}))
    q.append(("Refresh nach Sync: 1000 Zeilen, Threads", list_sql(["m.folder = :folder"]), {"folder": inbox, "limit": 1001, "offset": 0}))
    q.append(("messagesOf (Thread einer Zeile)", "SELECT x.id FROM message m JOIN message x ON x.folder = m.folder AND x.thread = m.thread WHERE m.id = :id",
              {"id": int(ids["plain"].split(",")[0])}))
    q.append(("FolderModel: ungelesen gesamt", "SELECT COALESCE(SUM(unread), 0) FROM folder WHERE role = 1", {}))
    q.append(("FolderModel: Ordner eines Kontos", "SELECT id, path, name, delimiter, role, unread FROM folder WHERE account = :a AND subscribed = 1"
              " ORDER BY role = 0, role, path COLLATE NOCASE", {"a": 1}))
    q.append(("Backend.hasFolder", "SELECT 1 FROM folder o JOIN folder f ON f.account = o.account WHERE o.id = :f AND f.role = :r AND f.id != :f AND f.selectable = 1",
              {"f": inbox, "r": 4}))
    q.append(("Message::load", "SELECT m.folder, m.subject, m.sender_name, m.sender_address, m.recipients, m.cc, m.date, m.flags, m.body_state, b.plain, b.html,"
              " f.role, m.thread, m.bcc, m.reply_to, m.list_unsubscribe FROM message m JOIN folder f ON f.id = m.folder LEFT JOIN body b ON b.message = m.id WHERE m.id = :id",
              {"id": int(ids["html"].split(",")[0])}))
    q.append(("Addresses::suggest 'an'", "SELECT sender_name, sender_address, MAX(date) FROM message WHERE sender_address != ''"
              " AND (sender_name LIKE :p ESCAPE '\\' OR sender_address LIKE :p ESCAPE '\\') GROUP BY lower(sender_address) ORDER BY 3 DESC LIMIT 20",
              {"p": "%an%"}))
    return q


def variant_queries(ids, db):
    """The proposed forms, for the comparison."""
    inbox = int(ids["inbox"])
    q = []
    # keyset: the last row of the page before
    for off in (0, 1000, 5000, 10000, 20000):
        if off == 0:
            sql = list_sql(["m.folder = :folder"], newest=NEWEST_RV).replace(" OFFSET :offset", "")
            q.append(("Liste Posteingang, Threads, OFFSET %d" % off, sql, {"folder": inbox, "limit": 101}))
            continue
        last = db.execute(list_sql(["m.folder = :folder"], newest=NEWEST_RV), {"folder": inbox, "limit": 1, "offset": off - 1}).fetchone()
        q.append(("Liste Posteingang, Threads, OFFSET %d" % off, list_sql(["m.folder = :folder"], newest=NEWEST_RV, keyset=True),
                  {"folder": inbox, "limit": 101, "kdate": last[1], "kid": last[0]}))
    q.append(("Liste Mailingliste, Threads, OFFSET 0", list_sql(["m.folder = :folder"], newest=NEWEST_RV).replace(" OFFSET :offset", ""),
              {"folder": int(ids["list"]), "limit": 101}))
    q.append(("Alle Posteingänge, Threads, OFFSET 0", list_sql(["f.role = 1"], newest=NEWEST_RV).replace(" OFFSET :offset", ""), {"limit": 101}))
    q.append(("Refresh nach Sync: 1000 Zeilen, Threads", list_sql(["m.folder = :folder"], newest=NEWEST_RV).replace(" OFFSET :offset", ""),
              {"folder": inbox, "limit": 1001}))
    return q


VARIANT_DDL = "CREATE INDEX IF NOT EXISTS message_folder_thread ON message (folder, thread, date);"


def run(db, qs, reps, plans, label):
    out = {}
    print("\n### %s\n" % label)
    print("| Abfrage | Zeilen | Median ms | Max ms |")
    print("|---|---|---|---|")
    for name, sql, args in qs:
        med, mx, rows = timed(db, sql, args, reps)
        out[name] = med
        print("| %s | %d | %.1f | %.1f |" % (name, rows, med, mx))
        if plans:
            for line in plan(db, sql, args):
                print("|   plan: %s | | | |" % line)
    return out


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("dir")
    ap.add_argument("--plans", action="store_true")
    ap.add_argument("--no-variants", action="store_true")
    ap.add_argument("--reps", type=int, default=5)
    a = ap.parse_args()
    ids = dict(l.strip().split("=", 1) for l in open(os.path.join(a.dir, "perf-ids.txt")) if "=" in l)
    path = os.path.join(a.dir, "data", "postling", "mail.db")
    print("SQLite %s, %s" % (sqlite3.sqlite_version, path))
    db = sqlite3.connect("file:%s?mode=ro" % path, uri=True)
    base = run(db, queries(ids), a.reps, a.plans, "Wie in src/app (Schema v1, ohne ANALYZE)")
    db.close()
    if a.no_variants:
        return
    copy = os.path.join(a.dir, "variant.db")
    shutil.copyfile(path, copy)
    db = sqlite3.connect(copy)
    t = time.perf_counter()
    db.executescript(VARIANT_DDL)
    print("\nIndex message_folder_thread angelegt in %.0f ms, Datei +%.1f MB" % ((time.perf_counter() - t) * 1000,
          (os.path.getsize(copy) - os.path.getsize(path)) / 1e6))
    idx = run(db, queries(ids), a.reps, a.plans, "Mit Index (folder, thread, date), Abfragen unverändert")
    var = run(db, variant_queries(ids, db), a.reps, a.plans, "Mit Index + Zeilenwert-Vergleich + Keyset statt OFFSET")
    db.close()
    os.remove(copy)
    print("\n### Vergleich (Median ms)\n")
    print("| Abfrage | wie src | + Index | + Index, Zeilenwert, Keyset |")
    print("|---|---|---|---|")
    for name in base:
        if name in var or name in idx:
            print("| %s | %.1f | %.1f | %s |" % (name, base[name], idx.get(name, 0), "%.1f" % var[name] if name in var else ""))


if __name__ == "__main__":
    main()
