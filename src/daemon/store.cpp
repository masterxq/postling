// SPDX-FileCopyrightText: 2026 masterxq
// SPDX-License-Identifier: GPL-3.0-or-later

#include "store.h"

#include <QDir>
#include <QFileInfo>
#include <QSet>

namespace Postling
{

namespace
{

// Usual names of the special folders, for servers without SPECIAL-USE.
FolderRole guessRole(const QString &path, const QString &name)
{
    if (path.compare(QLatin1String("INBOX"), Qt::CaseInsensitive) == 0) {
        return FolderRole::Inbox;
    }
    static const QHash<QString, FolderRole> names = {
        {QStringLiteral("drafts"), FolderRole::Drafts},
        {QStringLiteral("draft"), FolderRole::Drafts},
        {QStringLiteral("entwürfe"), FolderRole::Drafts},
        {QStringLiteral("sent"), FolderRole::Sent},
        {QStringLiteral("sent items"), FolderRole::Sent},
        {QStringLiteral("sent messages"), FolderRole::Sent},
        {QStringLiteral("sent mail"), FolderRole::Sent},
        {QStringLiteral("gesendet"), FolderRole::Sent},
        {QStringLiteral("gesendete objekte"), FolderRole::Sent},
        {QStringLiteral("gesendete elemente"), FolderRole::Sent},
        {QStringLiteral("archive"), FolderRole::Archive},
        {QStringLiteral("archives"), FolderRole::Archive},
        {QStringLiteral("archiv"), FolderRole::Archive},
        {QStringLiteral("spam"), FolderRole::Spam},
        {QStringLiteral("junk"), FolderRole::Spam},
        {QStringLiteral("junk e-mail"), FolderRole::Spam},
        {QStringLiteral("bulk mail"), FolderRole::Spam},
        {QStringLiteral("trash"), FolderRole::Trash},
        {QStringLiteral("deleted items"), FolderRole::Trash},
        {QStringLiteral("deleted messages"), FolderRole::Trash},
        {QStringLiteral("papierkorb"), FolderRole::Trash},
        {QStringLiteral("gelöschte elemente"), FolderRole::Trash},
        {QStringLiteral("gelöschte objekte"), FolderRole::Trash},
    };
    return names.value(name.toLower(), FolderRole::None);
}

Part readPart(Statement &q, int first)
{
    Part p;
    p.partId = q.text(first);
    p.type = q.text(first + 1);
    p.name = q.text(first + 2);
    p.contentId = q.text(first + 3);
    p.size = q.int64(first + 4);
    p.encoding = q.text(first + 5);
    p.charset = q.text(first + 6);
    p.kind = Part::Kind(q.int64(first + 7));
    p.local = q.int64(first + 8) != 0;
    return p;
}

// Text for a NOT NULL column: a null QString would bind NULL.
QString text(const QString &s)
{
    return s.isNull() ? QStringLiteral("") : s;
}

constexpr char PartColumns[] = "part_id, type, name, content_id, size, encoding, charset, kind, local";

Store::Folder readFolder(Statement &q)
{
    Store::Folder f;
    f.id = q.int64(0);
    f.account = q.int64(1);
    f.path = q.text(2);
    f.name = q.text(3);
    f.delimiter = q.text(4);
    f.role = FolderRole(q.int64(5));
    f.selectable = q.int64(6) != 0;
    f.subscribed = q.int64(7) != 0;
    f.sync = q.int64(8) != 0;
    f.notify = q.int64(9) != 0;
    f.uidValidity = q.int64(10);
    f.uidNext = q.int64(11);
    f.highestModSeq = q.int64(12);
    f.backfill = q.int64(13);
    return f;
}

constexpr char FolderColumns[] =
    "id, account, path, name, delimiter, role, selectable, subscribed, sync, notify, uidvalidity, uidnext, highestmodseq, backfill";

Store::Account readAccount(Statement &q)
{
    Store::Account a;
    a.id = q.int64(0);
    a.koaId = q.text(1);
    a.email = q.text(2);
    a.state = AccountState(q.int64(3));
    a.error = q.text(4);
    a.lastSync = q.int64(5);
    return a;
}

constexpr char AccountColumns[] = "id, koa_id, email, state, error, last_sync";

}

bool Store::open(const QString &path, QString *error)
{
    QDir().mkpath(QFileInfo(path).absolutePath());
    if (!m_db.open(path, Database::Mode::Write) || !Schema::configureWriter(m_db)) {
        if (error) {
            *error = m_db.errorText();
        }
        return false;
    }
    if (!Schema::createOrUpgrade(m_db, error)) {
        return false;
    }
    // Wherever a message leaves the database, its files have to follow.
    return m_db.exec("CREATE TEMP TABLE gone (message INTEGER PRIMARY KEY)")
        && m_db.exec("CREATE TEMP TRIGGER message_gone AFTER DELETE ON main.message BEGIN INSERT OR IGNORE INTO gone VALUES (old.id); END");
}

void Store::removeFilesOfGone()
{
    QList<qint64> rows;
    {
        Statement q(m_db, "SELECT message FROM temp.gone");
        while (q.step() == Statement::Row) {
            rows.append(q.int64(0));
        }
    }
    if (rows.isEmpty()) {
        return;
    }
    for (qint64 row : std::as_const(rows)) {
        QDir dir(QStringLiteral("%1/%2").arg(partsPath()).arg(row));
        if (dir.exists()) {
            dir.removeRecursively();
        }
    }
    m_db.exec("DELETE FROM temp.gone");
}

QList<Store::Account> Store::accounts()
{
    QList<Account> result;
    Statement q(m_db, QByteArray("SELECT ").append(AccountColumns).append(" FROM account ORDER BY position, id").constData());
    while (q.step() == Statement::Row) {
        result.append(readAccount(q));
    }
    return result;
}

Store::Account Store::account(qint64 id)
{
    Statement q(m_db, QByteArray("SELECT ").append(AccountColumns).append(" FROM account WHERE id = ?").constData());
    q.bind(1, id);
    return q.step() == Statement::Row ? readAccount(q) : Account{};
}

qint64 Store::accountForKoaId(const QString &koaId)
{
    Statement q(m_db, "SELECT id FROM account WHERE koa_id = ?");
    q.bind(1, koaId);
    return q.step() == Statement::Row ? q.int64(0) : 0;
}

qint64 Store::addAccount(const QString &koaId, const QString &email)
{
    Statement q(m_db, "INSERT INTO account (koa_id, email, position) VALUES (?, ?, (SELECT COALESCE(MAX(position), 0) + 1 FROM account))");
    q.bind(1, koaId).bind(2, email);
    return q.run() ? m_db.lastInsertId() : 0;
}

bool Store::removeAccount(qint64 id)
{
    Statement q(m_db, "DELETE FROM account WHERE id = ?");
    q.bind(1, id);
    return q.run();
}

bool Store::setAccountEmail(qint64 id, const QString &email)
{
    Statement q(m_db, "UPDATE account SET email = ? WHERE id = ? AND email != ?");
    q.bind(1, email).bind(2, id).bind(3, email);
    return q.run();
}

bool Store::setAccountState(qint64 id, AccountState state, const QString &error)
{
    Statement q(m_db, "UPDATE account SET state = ?, error = ? WHERE id = ?");
    q.bind(1, qint64(state)).bind(2, error).bind(3, id);
    return q.run();
}

bool Store::setAccountSynced(qint64 id, qint64 time)
{
    Statement q(m_db, "UPDATE account SET last_sync = ?, state = 0, error = NULL WHERE id = ?");
    q.bind(1, time).bind(2, id);
    return q.run();
}

QList<Store::Folder> Store::folders(qint64 account)
{
    QList<Folder> result;
    Statement q(m_db, QByteArray("SELECT ").append(FolderColumns).append(" FROM folder WHERE account = ? ORDER BY role = 0, role, path").constData());
    q.bind(1, account);
    while (q.step() == Statement::Row) {
        result.append(readFolder(q));
    }
    return result;
}

Store::Folder Store::folder(qint64 id)
{
    Statement q(m_db, QByteArray("SELECT ").append(FolderColumns).append(" FROM folder WHERE id = ?").constData());
    q.bind(1, id);
    return q.step() == Statement::Row ? readFolder(q) : Folder{};
}

bool Store::reconcileFolders(qint64 account, const QList<RemoteFolder> &remote)
{
    Transaction t(m_db);
    if (!t.isActive()) {
        return false;
    }
    QHash<QString, Folder> known;
    QSet<int> rolesTaken;
    for (const Folder &f : folders(account)) {
        known.insert(f.path, f);
    }
    // Roles named by the server win over guessed ones.
    for (const RemoteFolder &r : remote) {
        if (r.role != FolderRole::None) {
            rolesTaken.insert(int(r.role));
        }
    }
    // A guessed role stays with the folder that has it; among the others
    // the first of the list gets it.
    QList<RemoteFolder> ordered = remote;
    std::stable_sort(ordered.begin(), ordered.end(), [&known](const RemoteFolder &a, const RemoteFolder &b) {
        return known.value(a.path).role != FolderRole::None && known.value(b.path).role == FolderRole::None;
    });
    QSet<QString> listed;
    QSet<int> rolesGiven;
    for (const RemoteFolder &r : std::as_const(ordered)) {
        listed.insert(r.path);
        const QString name = r.delimiter.isEmpty() ? r.path : r.path.section(r.delimiter, -1);
        FolderRole role = r.role;
        if (role == FolderRole::None) {
            role = guessRole(r.path, name);
            if (role != FolderRole::None && rolesTaken.contains(int(role))) {
                role = FolderRole::None;
            }
        }
        if (role != FolderRole::None) {
            if (rolesGiven.contains(int(role))) {
                role = FolderRole::None;
            } else {
                rolesGiven.insert(int(role));
            }
        }
        const auto it = known.constFind(r.path);
        if (it == known.constEnd()) {
            Statement q(m_db,
                        "INSERT INTO folder (account, path, name, delimiter, role, selectable, subscribed, sync, notify)"
                        " VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?)");
            q.bind(1, account).bind(2, r.path).bind(3, text(name)).bind(4, r.delimiter).bind(5, qint64(role));
            q.bind(6, qint64(r.selectable)).bind(7, qint64(r.subscribed));
            // Spam and trash are looked at on demand, not kept up to date.
            const bool sync = r.selectable && r.subscribed && role != FolderRole::Spam && role != FolderRole::Trash;
            q.bind(8, qint64(sync)).bind(9, qint64(role == FolderRole::Inbox));
            if (!q.run()) {
                return false;
            }
        } else if (it->role != role || it->selectable != r.selectable || it->subscribed != r.subscribed || it->delimiter != r.delimiter) {
            Statement q(m_db, "UPDATE folder SET role = ?, selectable = ?, subscribed = ?, delimiter = ?, name = ? WHERE id = ?");
            q.bind(1, qint64(role)).bind(2, qint64(r.selectable)).bind(3, qint64(r.subscribed)).bind(4, r.delimiter).bind(5, name).bind(6, it->id);
            if (!q.run()) {
                return false;
            }
        }
    }
    for (const Folder &f : std::as_const(known)) {
        if (!listed.contains(f.path) && f.role != FolderRole::Outbox) {
            Statement q(m_db, "DELETE FROM folder WHERE id = ?");
            q.bind(1, f.id);
            if (!q.run()) {
                return false;
            }
        }
    }
    return t.commit();
}

bool Store::setFolderState(qint64 folder, qint64 uidValidity, qint64 uidNext, qint64 highestModSeq)
{
    Statement q(m_db, "UPDATE folder SET uidvalidity = ?, uidnext = ?, highestmodseq = ? WHERE id = ?");
    q.bind(1, uidValidity).bind(2, uidNext).bind(3, highestModSeq).bind(4, folder);
    return q.run();
}

bool Store::setFolderBackfill(qint64 folder, qint64 lowestUid)
{
    Statement q(m_db, "UPDATE folder SET backfill = ? WHERE id = ?");
    q.bind(1, lowestUid).bind(2, folder);
    return q.run();
}

bool Store::setFolderSynced(qint64 folder, qint64 time)
{
    Statement q(m_db, "UPDATE folder SET last_sync = ? WHERE id = ?");
    q.bind(1, time).bind(2, folder);
    return q.run();
}

bool Store::setFolderSync(qint64 folder, bool sync)
{
    Statement q(m_db, "UPDATE folder SET sync = ? WHERE id = ? AND role != 7");
    q.bind(1, qint64(sync)).bind(2, folder);
    return q.run();
}

bool Store::resetFolder(qint64 folder)
{
    Transaction t(m_db);
    if (!t.isActive()) {
        return false;
    }
    Statement del(m_db, "DELETE FROM message WHERE folder = ? AND uid IS NOT NULL");
    del.bind(1, folder);
    Statement upd(m_db, "UPDATE folder SET uidvalidity = NULL, uidnext = NULL, highestmodseq = NULL, backfill = NULL, total = 0, unread = 0 WHERE id = ?");
    upd.bind(1, folder);
    return del.run() && upd.run() && t.commit();
}

qint64 Store::threadFor(qint64 account, const Header &header)
{
    QStringList ids = header.references;
    if (!header.inReplyTo.isEmpty()) {
        ids.append(header.inReplyTo);
    }
    if (!header.messageId.isEmpty()) {
        ids.append(header.messageId);
    }
    ids.removeDuplicates();

    QList<qint64> threads;
    for (const QString &id : std::as_const(ids)) {
        Statement q(m_db, "SELECT thread FROM thread_ref WHERE account = ? AND message_id = ?");
        q.bind(1, account).bind(2, id);
        if (q.step() == Statement::Row && !threads.contains(q.int64(0))) {
            threads.append(q.int64(0));
        }
    }
    qint64 thread = 0;
    if (threads.isEmpty()) {
        m_db.exec("UPDATE meta SET value = value + 1 WHERE key = 'thread'");
        Statement q(m_db, "SELECT value FROM meta WHERE key = 'thread'");
        if (q.step() == Statement::Row) {
            thread = q.int64(0);
        }
    } else {
        thread = *std::min_element(threads.constBegin(), threads.constEnd());
        // The message connects conversations that were apart so far.
        for (qint64 other : std::as_const(threads)) {
            if (other == thread) {
                continue;
            }
            Statement m(m_db, "UPDATE message SET thread = ? WHERE thread = ?");
            m.bind(1, thread).bind(2, other).run();
            Statement r(m_db, "UPDATE thread_ref SET thread = ? WHERE thread = ?");
            r.bind(1, thread).bind(2, other).run();
        }
    }
    for (const QString &id : std::as_const(ids)) {
        Statement q(m_db, "INSERT OR IGNORE INTO thread_ref (account, message_id, thread) VALUES (?, ?, ?)");
        q.bind(1, account).bind(2, id).bind(3, thread).run();
    }
    return thread;
}

void Store::indexMessage(qint64 row, const Header &header, const QString &body)
{
    Statement del(m_db, "DELETE FROM search WHERE rowid = ?");
    del.bind(1, row).run();
    Statement q(m_db, "INSERT INTO search (rowid, subject, sender, recipients, body) VALUES (?, ?, ?, ?, ?)");
    q.bind(1, row).bind(2, header.subject).bind(3, header.senderName + QLatin1Char(' ') + header.senderAddress);
    q.bind(4, header.recipients + QLatin1Char(' ') + header.cc).bind(5, body);
    q.run();
}

bool Store::addMessages(qint64 folder, const QList<Header> &headers, QList<qint64> *newRows, qint64 newFrom)
{
    Transaction t(m_db);
    if (!t.isActive()) {
        return false;
    }
    const qint64 account = this->folder(folder).account;
    if (!account) {
        return false;
    }
    Statement exists(m_db, "SELECT 1 FROM message WHERE folder = ? AND uid = ?");
    Statement insert(m_db,
                     "INSERT INTO message (folder, uid, thread, message_id, in_reply_to, refs, subject, sender_name, sender_address,"
                     " recipients, cc, bcc, reply_to, list_unsubscribe, date, received, size, flags, attachments, notified)"
                     " VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)");
    Statement part(m_db,
                   "INSERT OR REPLACE INTO part (message, part_id, type, name, content_id, size, encoding, charset, kind)"
                   " VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?)");
    for (const Header &h : headers) {
        exists.reset();
        exists.bind(1, folder).bind(2, h.uid);
        if (exists.step() == Statement::Row) {
            continue;
        }
        const qint64 thread = threadFor(account, h);
        int attachments = 0;
        for (const Part &p : h.parts) {
            attachments += p.kind == Part::Attachment;
        }
        insert.reset();
        insert.bind(1, folder).bind(2, h.uid).bind(3, thread).bind(4, h.messageId).bind(5, h.inReplyTo);
        insert.bind(6, h.references.join(QLatin1Char(' '))).bind(7, text(h.subject)).bind(8, text(h.senderName)).bind(9, text(h.senderAddress));
        insert.bind(10, text(h.recipients)).bind(11, text(h.cc)).bind(12, text(h.bcc)).bind(13, text(h.replyTo)).bind(14, h.listUnsubscribe);
        insert.bind(15, h.date).bind(16, h.received).bind(17, h.size).bind(18, qint64(h.flags)).bind(19, qint64(attachments));
        insert.bind(20, qint64(h.uid < newFrom));
        if (!insert.run()) {
            return false;
        }
        const qint64 row = m_db.lastInsertId();
        for (const Part &p : h.parts) {
            part.reset();
            part.bind(1, row).bind(2, p.partId).bind(3, p.type).bind(4, text(p.name)).bind(5, p.contentId).bind(6, p.size);
            part.bind(7, text(p.encoding)).bind(8, text(p.charset)).bind(9, qint64(p.kind));
            if (!part.run()) {
                return false;
            }
        }
        indexMessage(row, h, QString());
        if (newRows) {
            newRows->append(row);
        }
    }
    return t.commit();
}

bool Store::setFlags(qint64 folder, const QHash<qint64, int> &flagsByUid)
{
    Transaction t(m_db);
    if (!t.isActive()) {
        return false;
    }
    Statement q(m_db, "UPDATE message SET flags = ?1 WHERE folder = ?2 AND uid = ?3 AND pending = 0 AND flags != ?1");
    for (auto it = flagsByUid.constBegin(); it != flagsByUid.constEnd(); ++it) {
        q.reset();
        q.bind(1, qint64(it.value())).bind(2, folder).bind(3, it.key());
        if (!q.run()) {
            return false;
        }
    }
    return t.commit();
}

bool Store::removeUids(qint64 folder, const QList<qint64> &uids)
{
    Transaction t(m_db);
    if (!t.isActive()) {
        return false;
    }
    Statement q(m_db, "DELETE FROM message WHERE folder = ? AND uid = ?");
    for (qint64 uid : uids) {
        q.reset();
        q.bind(1, folder).bind(2, uid);
        if (!q.run()) {
            return false;
        }
    }
    return t.commit();
}

QList<qint64> Store::uids(qint64 folder)
{
    QList<qint64> result;
    Statement q(m_db, "SELECT uid FROM message WHERE folder = ? AND uid IS NOT NULL ORDER BY uid");
    q.bind(1, folder);
    while (q.step() == Statement::Row) {
        result.append(q.int64(0));
    }
    return result;
}

QList<qint64> Store::rowsForUids(qint64 folder, const QList<qint64> &uids)
{
    QList<qint64> rows;
    Statement q(m_db, "SELECT id FROM message WHERE folder = ? AND uid = ?");
    for (qint64 uid : uids) {
        q.reset();
        q.bind(1, folder).bind(2, uid);
        if (q.step() == Statement::Row) {
            rows.append(q.int64(0));
        }
    }
    return rows;
}

bool Store::queueSearch(qint64 folder, const QString &text)
{
    const Folder f = this->folder(folder);
    return f.id && addOperation(f.account, OperationKind::Search, folder, 0, 0, 0, text);
}

qint64 Store::highestUid(qint64 folder)
{
    Statement q(m_db, "SELECT MAX(uid) FROM message WHERE folder = ?");
    q.bind(1, folder);
    return q.step() == Statement::Row ? q.int64(0) : 0;
}

QList<Part> Store::parts(qint64 message)
{
    QList<Part> result;
    Statement q(m_db, QByteArray("SELECT ").append(PartColumns).append(" FROM part WHERE message = ? ORDER BY part_id").constData());
    q.bind(1, message);
    while (q.step() == Statement::Row) {
        result.append(readPart(q, 0));
    }
    std::sort(result.begin(), result.end(), [](const Part &a, const Part &b) {
        return partIdLess(a.partId, b.partId);
    });
    return result;
}

Store::BodyRequest Store::bodyRequest(qint64 message)
{
    BodyRequest r;
    Statement q(m_db, "SELECT uid FROM message WHERE id = ? AND uid IS NOT NULL");
    q.bind(1, message);
    if (q.step() != Statement::Row) {
        return r;
    }
    r.message = message;
    r.uid = q.int64(0);
    for (const Part &p : parts(message)) {
        if (p.kind == Part::TextBody || p.kind == Part::HtmlBody) {
            r.parts.append(p);
        }
    }
    return r;
}

QList<Store::BodyRequest> Store::messagesWithoutBody(qint64 folder, qint64 since, qint64 maxTextBytes, int limit)
{
    QList<BodyRequest> result;
    // Messages with more text than wanted stay without: they are not looked
    // at again in this query, their text comes when they are opened.
    Statement q(m_db,
                "SELECT m.id FROM message m WHERE m.folder = ? AND m.body_state = 0 AND m.uid IS NOT NULL AND m.date >= ?"
                " AND (SELECT COALESCE(SUM(p.size), 0) FROM part p WHERE p.message = m.id AND p.kind < 2) <= ?"
                " ORDER BY m.date DESC LIMIT ?");
    q.bind(1, folder).bind(2, since).bind(3, maxTextBytes).bind(4, qint64(limit));
    QList<qint64> rows;
    while (q.step() == Statement::Row) {
        rows.append(q.int64(0));
    }
    for (qint64 row : std::as_const(rows)) {
        result.append(bodyRequest(row));
    }
    return result;
}

bool Store::setBody(qint64 message, const QString &plain, const QString &html, const QString &preview)
{
    Transaction t(m_db);
    if (!t.isActive()) {
        return false;
    }
    Statement body(m_db, "INSERT OR REPLACE INTO body (message, plain, html, bytes) VALUES (?, ?, ?, ?)");
    body.bind(1, message).bind(2, plain).bind(3, html).bind(4, qint64(plain.size() + html.size()));
    Statement msg(m_db, "UPDATE message SET body_state = 1, preview = ? WHERE id = ?");
    msg.bind(1, text(preview)).bind(2, message);
    if (!body.run() || !msg.run()) {
        return false;
    }
    Statement h(m_db, "SELECT subject, sender_name, sender_address, recipients, cc FROM message WHERE id = ?");
    h.bind(1, message);
    if (h.step() == Statement::Row) {
        Header header;
        header.subject = h.text(0);
        header.senderName = h.text(1);
        header.senderAddress = h.text(2);
        header.recipients = h.text(3);
        header.cc = h.text(4);
        indexMessage(message, header, plain);
    }
    return t.commit();
}

bool Store::setBodyEmpty(qint64 message)
{
    Statement q(m_db, "UPDATE message SET body_state = 2 WHERE id = ?");
    q.bind(1, message);
    return q.run();
}

bool Store::setPartLocal(qint64 message, const QString &partId, bool local)
{
    Statement q(m_db, "UPDATE part SET local = ? WHERE message = ? AND part_id = ?");
    q.bind(1, qint64(local)).bind(2, message).bind(3, partId);
    return q.run();
}

bool Store::updateCounts(qint64 folder)
{
    Statement q(m_db,
                "UPDATE folder SET total = (SELECT COUNT(*) FROM message WHERE folder = ?1),"
                " unread = (SELECT COUNT(*) FROM message WHERE folder = ?1 AND flags & 1 = 0) WHERE id = ?1");
    q.bind(1, folder);
    return q.run();
}

Store::MessageRef Store::messageRef(qint64 message)
{
    MessageRef r;
    Statement q(m_db, "SELECT m.folder, f.account, m.uid, m.flags FROM message m JOIN folder f ON f.id = m.folder WHERE m.id = ?");
    q.bind(1, message);
    if (q.step() == Statement::Row) {
        r.id = message;
        r.folder = q.int64(0);
        r.account = q.int64(1);
        r.uid = q.int64(2);
        r.flags = int(q.int64(3));
    }
    return r;
}

qint64 Store::folderByRole(qint64 account, FolderRole role)
{
    Statement q(m_db, "SELECT id FROM folder WHERE account = ? AND role = ? AND selectable = 1 ORDER BY id LIMIT 1");
    q.bind(1, account).bind(2, qint64(role));
    return q.step() == Statement::Row ? q.int64(0) : 0;
}

bool Store::addOperation(qint64 account, OperationKind kind, qint64 folder, qint64 uid, qint64 message, qint64 arg, const QString &text)
{
    Statement q(m_db, "INSERT INTO operation (account, kind, folder, uid, message, arg, text, created) VALUES (?, ?, ?, ?, ?, ?, ?, strftime('%s', 'now'))");
    q.bind(1, account).bind(2, qint64(kind)).bind(3, folder);
    if (uid) {
        q.bind(4, uid);
    } else {
        q.bindNull(4);
    }
    q.bind(5, message).bind(6, arg).bind(7, text);
    return q.run();
}

namespace
{
constexpr char CountsSql[] = "UPDATE folder SET total = (SELECT COUNT(*) FROM message WHERE folder = ?1),"
                             " unread = (SELECT COUNT(*) FROM message WHERE folder = ?1 AND flags & 1 = 0) WHERE id = ?1";
}

bool Store::queueFlags(const QList<qint64> &messages, int set, int clear, QSet<qint64> *folders)
{
    Transaction t(m_db);
    if (!t.isActive()) {
        return false;
    }
    QSet<qint64> touched;
    Statement update(m_db, "UPDATE message SET flags = ?, pending = pending + ? WHERE id = ?");
    for (qint64 message : messages) {
        const MessageRef m = messageRef(message);
        const int flags = (m.flags | set) & ~clear;
        if (!m.id || flags == m.flags) {
            continue;
        }
        // A message the server does not know and is not about to know
        // (a draft that was never uploaded) changes here only.
        Statement waiting(m_db, "SELECT 1 FROM operation WHERE message = ? AND kind IN (2, 5) LIMIT 1");
        waiting.bind(1, message);
        const bool queue = m.uid || waiting.step() == Statement::Row;
        update.reset();
        update.bind(1, qint64(flags)).bind(2, qint64(queue)).bind(3, message);
        if (!update.run()) {
            return false;
        }
        if (queue && !addOperation(m.account, OperationKind::StoreFlags, m.folder, m.uid, message, (qint64(set) << 16) | clear)) {
            return false;
        }
        touched.insert(m.folder);
    }
    Statement counts(m_db, CountsSql);
    for (qint64 folder : std::as_const(touched)) {
        counts.reset();
        counts.bind(1, folder);
        if (!counts.run()) {
            return false;
        }
    }
    if (folders) {
        folders->unite(touched);
    }
    return t.commit();
}

bool Store::queueMove(const QList<qint64> &messages, qint64 target, QSet<qint64> *folders)
{
    const Folder to = folder(target);
    if (!to.id) {
        return false;
    }
    Transaction t(m_db);
    if (!t.isActive()) {
        return false;
    }
    QSet<qint64> touched;
    Statement update(m_db, "UPDATE message SET folder = ?, uid = NULL, pending = pending + 1 WHERE id = ?");
    for (qint64 message : messages) {
        const MessageRef m = messageRef(message);
        if (!m.id || m.folder == target || m.account != to.account) {
            continue;
        }
        update.reset();
        update.bind(1, target).bind(2, message);
        if (!update.run() || !addOperation(m.account, OperationKind::Move, m.folder, m.uid, message, target)) {
            return false;
        }
        touched.insert(m.folder);
        touched.insert(target);
    }
    Statement counts(m_db, CountsSql);
    for (qint64 folder : std::as_const(touched)) {
        counts.reset();
        counts.bind(1, folder);
        if (!counts.run()) {
            return false;
        }
    }
    if (folders) {
        folders->unite(touched);
    }
    return t.commit();
}

bool Store::queueExpunge(const QList<qint64> &messages, QSet<qint64> *folders)
{
    Transaction t(m_db);
    if (!t.isActive()) {
        return false;
    }
    QSet<qint64> touched;
    Statement remove(m_db, "DELETE FROM message WHERE id = ?");
    for (qint64 message : messages) {
        const MessageRef m = messageRef(message);
        if (!m.id) {
            continue;
        }
        // Without a UID the message is either local only, or a move is on
        // its way: then the UID comes with the end of the move.
        Statement moving(m_db, "SELECT 1 FROM operation WHERE message = ? AND kind = 2 LIMIT 1");
        moving.bind(1, message);
        if ((m.uid || moving.step() == Statement::Row) && !addOperation(m.account, OperationKind::Expunge, m.folder, m.uid, message, 0)) {
            return false;
        }
        remove.reset();
        remove.bind(1, message);
        if (!remove.run()) {
            return false;
        }
        touched.insert(m.folder);
    }
    Statement counts(m_db, CountsSql);
    for (qint64 folder : std::as_const(touched)) {
        counts.reset();
        counts.bind(1, folder);
        if (!counts.run()) {
            return false;
        }
    }
    if (folders) {
        folders->unite(touched);
    }
    return t.commit();
}

bool Store::queueFetch(OperationKind kind, qint64 message, const QString &partId)
{
    const MessageRef m = messageRef(message);
    if (!m.id) {
        return false;
    }
    Statement same(m_db, "SELECT 1 FROM operation WHERE message = ? AND kind = ? AND COALESCE(text, '') = ?");
    same.bind(1, message).bind(2, qint64(kind)).bind(3, text(partId));
    if (same.step() == Statement::Row) {
        return true;
    }
    return addOperation(m.account, kind, m.folder, m.uid, message, 0, partId);
}

QList<Store::Operation> Store::operations(qint64 account)
{
    QList<Operation> result;
    Statement q(m_db, "SELECT id, kind, folder, uid, message, arg, text, tries FROM operation WHERE account = ? ORDER BY id LIMIT 2000");
    q.bind(1, account);
    while (q.step() == Statement::Row) {
        Operation o;
        o.id = q.int64(0);
        o.account = account;
        o.kind = OperationKind(q.int64(1));
        o.folder = q.int64(2);
        o.uid = q.int64(3);
        o.message = q.int64(4);
        o.arg = q.int64(5);
        o.text = q.text(6);
        o.tries = int(q.int64(7));
        result.append(o);
    }
    return result;
}

bool Store::hasOperations(qint64 account)
{
    Statement q(m_db, "SELECT 1 FROM operation WHERE account = ? LIMIT 1");
    q.bind(1, account);
    return q.step() == Statement::Row;
}

bool Store::finishOperations(const QList<Operation> &operations)
{
    Transaction t(m_db);
    if (!t.isActive()) {
        return false;
    }
    Statement remove(m_db, "DELETE FROM operation WHERE id = ?");
    Statement pending(m_db, "UPDATE message SET pending = MAX(pending - 1, 0) WHERE id = ?");
    for (const Operation &o : operations) {
        remove.reset();
        remove.bind(1, o.id);
        if (!remove.run() || !m_db.changes()) {
            continue;
        }
        if (o.kind == OperationKind::StoreFlags || o.kind == OperationKind::Move) {
            pending.reset();
            pending.bind(1, o.message);
            pending.run();
        }
    }
    return t.commit();
}

bool Store::moveDone(const Operation &operation, qint64 newUid)
{
    Transaction t(m_db);
    if (!t.isActive()) {
        return false;
    }
    const qint64 target = operation.arg;
    // The message may have been sent on already: then the next step waits
    // for this UID.
    Statement next(m_db, "SELECT id FROM operation WHERE message = ? AND id > ? AND kind IN (2, 4) AND uid IS NULL ORDER BY id LIMIT 1");
    next.bind(1, operation.message).bind(2, operation.id);
    if (next.step() == Statement::Row) {
        const qint64 id = next.int64(0);
        if (newUid) {
            // Also the flags changed between this move and the next step.
            Statement set(m_db, "UPDATE operation SET uid = ? WHERE message = ? AND id > ? AND id <= ? AND kind IN (1, 2, 4) AND uid IS NULL");
            set.bind(1, newUid).bind(2, operation.message).bind(3, operation.id).bind(4, id);
            set.run();
        } else {
            // Nobody knows where it is now; the next look at the folder
            // brings it back.
            Statement drop(m_db, "DELETE FROM operation WHERE message = ? AND id > ?");
            drop.bind(1, operation.message).bind(2, operation.id);
            drop.run();
            Statement gone(m_db, "DELETE FROM message WHERE id = ?");
            gone.bind(1, operation.message);
            gone.run();
        }
    } else if (newUid) {
        Statement twin(m_db, "DELETE FROM message WHERE folder = ? AND uid = ? AND id != ?");
        twin.bind(1, target).bind(2, newUid).bind(3, operation.message);
        twin.run();
        Statement set(m_db, "UPDATE message SET uid = ? WHERE id = ? AND folder = ? AND uid IS NULL");
        set.bind(1, newUid).bind(2, operation.message).bind(3, target);
        set.run();
    } else {
        Statement gone(m_db, "DELETE FROM message WHERE id = ? AND uid IS NULL");
        gone.bind(1, operation.message);
        gone.run();
    }
    Statement remove(m_db, "DELETE FROM operation WHERE id = ?");
    remove.bind(1, operation.id);
    Statement pending(m_db, "UPDATE message SET pending = MAX(pending - 1, 0) WHERE id = ?");
    pending.bind(1, operation.message);
    if (!remove.run() || !pending.run()) {
        return false;
    }
    return t.commit();
}

bool Store::operationsFailed(qint64 account)
{
    Transaction t(m_db);
    if (!t.isActive()) {
        return false;
    }
    // Sends count their own tries and are never given up: the message
    // stays in the outbox until it is sent or the user removes it.
    Statement tries(m_db, "UPDATE operation SET tries = tries + 1 WHERE account = ? AND kind < 5");
    tries.bind(1, account);
    if (!tries.run()) {
        return false;
    }
    // Given up: what was changed here only is taken back by the next look
    // at the server. A moved message nobody could move is found again in
    // the folder it came from.
    Statement lost(m_db, "DELETE FROM message WHERE uid IS NULL AND id IN (SELECT message FROM operation WHERE account = ? AND kind = 2 AND tries >= 20)");
    lost.bind(1, account);
    Statement pending(m_db, "UPDATE message SET pending = 0 WHERE id IN (SELECT message FROM operation WHERE account = ? AND kind < 5 AND tries >= 20)");
    pending.bind(1, account);
    Statement drop(m_db, "DELETE FROM operation WHERE account = ? AND kind < 5 AND tries >= 20");
    drop.bind(1, account);
    if (!lost.run() || !pending.run() || !drop.run()) {
        return false;
    }
    return t.commit();
}

QList<Store::Operation> Store::takeFetches(qint64 account)
{
    QList<Operation> result;
    for (const Operation &o : operations(account)) {
        if (o.kind == OperationKind::FetchBody || o.kind == OperationKind::FetchPart || o.kind == OperationKind::Search) {
            result.append(o);
        }
    }
    Statement drop(m_db, "DELETE FROM operation WHERE account = ? AND kind >= 7");
    drop.bind(1, account);
    drop.run();
    return result;
}

QSet<qint64> Store::leavingUids(qint64 folder)
{
    QSet<qint64> result;
    Statement q(m_db, "SELECT uid FROM operation WHERE folder = ? AND kind IN (2, 4) AND uid IS NOT NULL");
    q.bind(1, folder);
    while (q.step() == Statement::Row) {
        result.insert(q.int64(0));
    }
    return result;
}

qint64 Store::outbox(qint64 account)
{
    if (const qint64 id = folderByRole(account, FolderRole::Outbox)) {
        return id;
    }
    // The path cannot be a folder of a server: it holds a control character.
    Statement q(m_db, "INSERT INTO folder (account, path, name, role, selectable, subscribed, sync, notify) VALUES (?, ?, 'Outbox', 7, 1, 0, 0, 0)");
    q.bind(1, account).bind(2, QStringLiteral("\x01outbox"));
    return q.run() ? m_db.lastInsertId() : 0;
}

qint64 Store::addLocal(qint64 folder, const Header &header, const QByteArray &raw, const QString &plain, const QString &preview, const QList<LocalFile> &files)
{
    Transaction t(m_db);
    if (!t.isActive()) {
        return 0;
    }
    const qint64 account = this->folder(folder).account;
    if (!account) {
        return 0;
    }
    const qint64 thread = threadFor(account, header);
    Statement insert(m_db,
                     "INSERT INTO message (folder, uid, thread, message_id, in_reply_to, refs, subject, sender_name, sender_address,"
                     " recipients, cc, bcc, reply_to, date, received, size, flags, attachments, preview, body_state, notified)"
                     " VALUES (?, NULL, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, 1, 1)");
    insert.bind(1, folder).bind(2, thread).bind(3, header.messageId).bind(4, header.inReplyTo).bind(5, header.references.join(QLatin1Char(' ')));
    insert.bind(6, text(header.subject)).bind(7, text(header.senderName)).bind(8, text(header.senderAddress)).bind(9, text(header.recipients));
    insert.bind(10, text(header.cc)).bind(11, text(header.bcc)).bind(12, text(header.replyTo)).bind(13, header.date).bind(14, header.date);
    insert.bind(15, header.size).bind(16, qint64(header.flags)).bind(17, qint64(files.size())).bind(18, text(preview));
    if (!insert.run()) {
        return 0;
    }
    const qint64 row = m_db.lastInsertId();
    Statement source(m_db, "INSERT INTO raw (message, data) VALUES (?, ?)");
    source.bind(1, row).bindBlob(2, raw);
    Statement body(m_db, "INSERT INTO body (message, plain, html, bytes) VALUES (?, ?, '', ?)");
    body.bind(1, row).bind(2, text(plain)).bind(3, qint64(plain.size()));
    if (!source.run() || !body.run()) {
        return 0;
    }
    Statement part(m_db, "INSERT INTO part (message, part_id, type, name, size, encoding, kind, local) VALUES (?, ?, ?, ?, ?, '', 3, 1)");
    for (int i = 0; i < files.size(); ++i) {
        part.reset();
        part.bind(1, row).bind(2, QStringLiteral("L%1").arg(i + 1)).bind(3, text(files.at(i).type)).bind(4, text(files.at(i).name)).bind(5, files.at(i).size);
        if (!part.run()) {
            return 0;
        }
    }
    indexMessage(row, header, plain);
    Statement counts(m_db, CountsSql);
    counts.bind(1, folder);
    counts.run();
    return t.commit() ? row : 0;
}

QByteArray Store::raw(qint64 message)
{
    Statement q(m_db, "SELECT data FROM raw WHERE message = ?");
    q.bind(1, message);
    return q.step() == Statement::Row ? q.blob(0) : QByteArray();
}

bool Store::removeLocal(qint64 message)
{
    const MessageRef m = messageRef(message);
    Statement q(m_db, "DELETE FROM message WHERE id = ?");
    q.bind(1, message);
    if (!q.run()) {
        return false;
    }
    return m.folder ? updateCounts(m.folder) : true;
}

bool Store::localUploaded(qint64 message, qint64 uid, qint64 folder)
{
    Transaction t(m_db);
    if (!t.isActive()) {
        return false;
    }
    const MessageRef m = messageRef(message);
    if (!m.id) {
        // Thrown away or replaced while the upload was on its way: the copy
        // on the server would come back as a message nobody wrote.
        const Folder f = this->folder(folder);
        if (f.id && !addOperation(f.account, OperationKind::Expunge, f.id, uid, 0, 0)) {
            return false;
        }
        return t.commit();
    }
    // The next look at the folder may have brought the message already.
    Statement twin(m_db, "DELETE FROM message WHERE folder = ? AND uid = ? AND id != ?");
    twin.bind(1, m.folder).bind(2, uid).bind(3, message);
    Statement set(m_db, "UPDATE message SET uid = ? WHERE id = ?");
    set.bind(1, uid).bind(2, message);
    Statement drop(m_db, "DELETE FROM raw WHERE message = ?");
    drop.bind(1, message);
    if (!twin.run() || !set.run() || !drop.run()) {
        return false;
    }
    return t.commit();
}

bool Store::localSent(qint64 message, qint64 folder)
{
    Transaction t(m_db);
    if (!t.isActive()) {
        return false;
    }
    const MessageRef m = messageRef(message);
    Statement move(m_db, "UPDATE message SET folder = ?, flags = flags | 1 WHERE id = ?");
    move.bind(1, folder).bind(2, message);
    if (!m.id || !move.run() || !addOperation(m.account, OperationKind::Append, folder, 0, message, 0)) {
        return false;
    }
    Statement counts(m_db, CountsSql);
    for (qint64 f : {m.folder, folder}) {
        counts.reset();
        counts.bind(1, f);
        counts.run();
    }
    return t.commit();
}

bool Store::queueAppend(qint64 message)
{
    const MessageRef m = messageRef(message);
    return m.id && addOperation(m.account, OperationKind::Append, m.folder, 0, message, 0);
}

bool Store::queueSend(qint64 message, qint64 original, const QString &how)
{
    const MessageRef m = messageRef(message);
    return m.id && addOperation(m.account, OperationKind::Send, m.folder, 0, message, original, how);
}

bool Store::setOperationError(qint64 operation, const QString &error)
{
    Statement q(m_db, "UPDATE operation SET error = ?, tries = tries + 1 WHERE id = ?");
    q.bind(1, error).bind(2, operation);
    return q.run();
}

QString Store::sendError(qint64 message)
{
    Statement q(m_db, "SELECT error FROM operation WHERE message = ? AND kind = 6");
    q.bind(1, message);
    return q.step() == Statement::Row ? q.text(0) : QString();
}

qint64 Store::bodyBytes()
{
    Statement q(m_db, "SELECT COALESCE(SUM(bytes), 0) FROM body");
    return q.step() == Statement::Row ? q.int64(0) : 0;
}

QList<Store::LocalPart> Store::localParts(int limit)
{
    QList<LocalPart> result;
    // Not the attachments of messages the server does not have yet.
    Statement q(m_db,
                "SELECT p.message, p.part_id, p.name FROM part p JOIN message m ON m.id = p.message"
                " WHERE p.local = 1 AND m.uid IS NOT NULL ORDER BY m.date LIMIT ?");
    q.bind(1, qint64(limit));
    while (q.step() == Statement::Row) {
        result.append({q.int64(0), q.text(1), q.text(2)});
    }
    return result;
}

qint64 Store::dropOldBodies(qint64 bytes)
{
    Transaction t(m_db);
    if (!t.isActive()) {
        return 0;
    }
    qint64 freed = 0;
    QList<qint64> rows;
    Statement q(m_db, "SELECT b.message, b.bytes FROM body b JOIN message m ON m.id = b.message WHERE m.uid IS NOT NULL AND m.pending = 0 ORDER BY m.date LIMIT 5000");
    while (freed < bytes && q.step() == Statement::Row) {
        rows.append(q.int64(0));
        freed += q.int64(1);
    }
    Statement drop(m_db, "DELETE FROM body WHERE message = ?");
    Statement state(m_db, "UPDATE message SET body_state = 0 WHERE id = ?");
    for (qint64 row : std::as_const(rows)) {
        drop.reset();
        drop.bind(1, row);
        state.reset();
        state.bind(1, row);
        if (!drop.run() || !state.run()) {
            return 0;
        }
    }
    return t.commit() ? freed : 0;
}

QList<Store::Unnotified> Store::takeUnnotified(qint64 account)
{
    QList<Unnotified> result;
    Transaction t(m_db);
    if (!t.isActive()) {
        return result;
    }
    Statement q(m_db,
                "SELECT m.id, m.folder, m.thread, m.sender_name, m.sender_address, m.subject, m.preview FROM message m"
                " JOIN folder f ON f.id = m.folder WHERE f.account = ? AND f.notify = 1 AND m.notified = 0 AND m.flags & 1 = 0"
                " ORDER BY m.date");
    q.bind(1, account);
    while (q.step() == Statement::Row) {
        Unnotified u;
        u.message = q.int64(0);
        u.folder = q.int64(1);
        u.thread = q.int64(2);
        u.senderName = q.text(3);
        u.senderAddress = q.text(4);
        u.subject = q.text(5);
        u.preview = q.text(6);
        result.append(u);
    }
    Statement done(m_db, "UPDATE message SET notified = 1 WHERE notified = 0 AND folder IN (SELECT id FROM folder WHERE account = ?)");
    done.bind(1, account);
    if (!done.run() || !t.commit()) {
        result.clear();
    }
    return result;
}

bool Store::markNotified(qint64 folder)
{
    Statement q(m_db, "UPDATE message SET notified = 1 WHERE folder = ? AND notified = 0");
    q.bind(1, folder);
    return q.run();
}

}
