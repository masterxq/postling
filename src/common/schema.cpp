// SPDX-FileCopyrightText: 2026 masterxq
// SPDX-License-Identifier: GPL-3.0-or-later

#include "schema.h"
#include "sqlite.h"

#include <QStandardPaths>

namespace Postling
{

QString databasePath()
{
    return QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation) + QLatin1String("/postling/mail.db");
}

QString partsPath()
{
    return QStandardPaths::writableLocation(QStandardPaths::GenericCacheLocation) + QLatin1String("/postling/parts");
}

QString partFile(qint64 message, const QString &partId, const QString &name)
{
    // Only the last component, and nothing that hides or leaves the folder.
    QString file = name.section(QLatin1Char('/'), -1).section(QLatin1Char('\\'), -1).trimmed();
    while (file.startsWith(QLatin1Char('.'))) {
        file.remove(0, 1);
    }
    if (file.isEmpty()) {
        file = QStringLiteral("part-%1").arg(partId);
    }
    // File systems count bytes (255 at most); the ending is kept.
    const qsizetype dot = file.lastIndexOf(QLatin1Char('.'));
    const QString ending = dot > 0 && file.size() - dot <= 12 ? file.mid(dot) : QString();
    QString stem = file.left(file.size() - ending.size()).left(120 - ending.size());
    while (stem.toUtf8().size() + ending.toUtf8().size() > 200 && !stem.isEmpty()) {
        stem.chop(stem.size() > 1 && stem.at(stem.size() - 1).isLowSurrogate() ? 2 : 1);
    }
    return QStringLiteral("%1/%2/%3/%4").arg(partsPath()).arg(message).arg(partId, stem + ending);
}

bool partIdLess(const QString &a, const QString &b)
{
    const auto left = QStringView(a).split(QLatin1Char('.'));
    const auto right = QStringView(b).split(QLatin1Char('.'));
    for (qsizetype i = 0; i < qMin(left.size(), right.size()); ++i) {
        bool numberLeft = false;
        bool numberRight = false;
        const int l = left.at(i).toInt(&numberLeft);
        const int r = right.at(i).toInt(&numberRight);
        if (numberLeft && numberRight) {
            if (l != r) {
                return l < r;
            }
        } else if (left.at(i) != right.at(i)) {
            return left.at(i) < right.at(i);
        }
    }
    return left.size() < right.size();
}

namespace Schema
{

/*
 * The headers of every message of every synchronised folder are stored; the
 * text (table body) and the attachments (files, table part) only for a part
 * of them. Removing a body or a part file never loses anything: the server
 * has it.
 *
 * message.uid is NULL for a message the server does not know yet (outbox,
 * unsent draft, moved and not yet confirmed); its source is in table raw.
 * message.pending counts the operations waiting for the message: while it is
 * not 0, the flags of the server do not replace the local ones.
 *
 * folder.backfill is the lowest UID whose headers are stored: older messages
 * are still fetched in the background. NULL: nothing stored yet, 1: complete.
 *
 * thread_ref maps every Message-ID seen in Message-ID, In-Reply-To and
 * References to the conversation it belongs to.
 */
static const char createV1[] = R"sql(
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
CREATE INDEX message_folder_thread ON message (folder, thread, date);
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
)sql";

bool configureWriter(Database &db)
{
    // NORMAL: after a power cut the last transactions may be missing, the
    // database stays consistent; everything in it comes back from the server
    // except queued operations, and those are committed with a checkpoint.
    return db.exec("PRAGMA journal_mode = WAL;"
                   "PRAGMA synchronous = NORMAL;"
                   "PRAGMA foreign_keys = ON;"
                   "PRAGMA temp_store = MEMORY;"
                   "PRAGMA journal_size_limit = 8388608;"
                   "PRAGMA busy_timeout = 5000;");
}

bool configureReader(Database &db)
{
    return db.exec("PRAGMA query_only = 1;"
                   "PRAGMA temp_store = MEMORY;"
                   "PRAGMA busy_timeout = 2000;");
}

int version(Database &db)
{
    Statement q(db, "PRAGMA user_version");
    if (q.step() != Statement::Row) {
        return 0;
    }
    return int(q.int64(0));
}

bool createOrUpgrade(Database &db, QString *error)
{
    const int have = version(db);
    if (have == SchemaVersion) {
        return true;
    }
    if (have > SchemaVersion) {
        if (error) {
            *error = QStringLiteral("database has version %1, this build knows %2").arg(have).arg(SchemaVersion);
        }
        return false;
    }
    Transaction t(db);
    if (!t.isActive() || !db.exec(createV1) || !t.commit()) {
        if (error) {
            *error = db.errorText();
        }
        return false;
    }
    return true;
}

}

}
