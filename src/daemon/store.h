// SPDX-FileCopyrightText: 2026 masterxq
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "schema.h"
#include "sqlite.h"

#include <QHash>
#include <QList>
#include <QSet>
#include <QString>
#include <QStringList>

namespace Postling
{

// A leaf of the MIME tree of a message, as the server describes it.
struct Part {
    enum Kind {
        // Shown as the message: the plain text or the HTML text.
        TextBody = 0,
        HtmlBody = 1,
        // Referred to by the HTML text (cid:).
        InlineImage = 2,
        Attachment = 3,
    };
    QString partId; // IMAP section, "1.2"
    QString type; // "image/png"
    QString name;
    QString contentId; // without < >
    qint64 size = 0; // encoded
    QString encoding; // "base64"
    QString charset;
    Kind kind = Attachment;
    bool local = false;
};

// The headers of a message as fetched from the server.
struct Header {
    qint64 uid = 0;
    QString messageId;
    QString inReplyTo;
    QStringList references;
    QString subject;
    QString senderName;
    QString senderAddress;
    QString recipients; // "Name <address>, ..."
    QString cc;
    QString bcc;
    QString replyTo;
    QString listUnsubscribe;
    qint64 date = 0; // seconds since the epoch
    qint64 received = 0;
    qint64 size = 0;
    int flags = 0;
    QList<Part> parts;
};

/*
 * The writer of the database: only the service has one. Every method is one
 * transaction. Methods return false when the database refused; errorText()
 * then says why.
 */
class Store
{
public:
    struct Account {
        qint64 id = 0;
        QString koaId;
        QString email;
        AccountState state = AccountState::Ok;
        QString error;
        qint64 lastSync = 0;
    };

    struct Folder {
        qint64 id = 0;
        qint64 account = 0;
        QString path;
        QString name;
        QString delimiter;
        FolderRole role = FolderRole::None;
        bool selectable = true;
        bool subscribed = true;
        bool sync = true;
        bool notify = false;
        qint64 uidValidity = 0;
        qint64 uidNext = 0;
        qint64 highestModSeq = 0;
        // Lowest UID whose headers are stored: 0 nothing yet, 1 complete.
        qint64 backfill = 0;
    };

    // What the server lists for a folder.
    struct RemoteFolder {
        QString path;
        QString delimiter;
        FolderRole role = FolderRole::None;
        bool selectable = true;
        bool subscribed = true;
    };

    // A message whose text is wanted.
    struct BodyRequest {
        qint64 message = 0;
        qint64 uid = 0;
        QList<Part> parts; // the text parts to fetch
    };

    struct Operation {
        qint64 id = 0;
        qint64 account = 0;
        OperationKind kind = OperationKind::StoreFlags;
        qint64 folder = 0;
        qint64 uid = 0;
        qint64 message = 0;
        qint64 arg = 0;
        QString text;
        int tries = 0;
    };

    // Where a message is.
    struct MessageRef {
        qint64 id = 0;
        qint64 folder = 0;
        qint64 account = 0;
        qint64 uid = 0; // 0: the server does not know it (yet)
        int flags = 0;
    };

    bool open(const QString &path, QString *error);
    Database &database()
    {
        return m_db;
    }
    QString errorText() const
    {
        return m_db.errorText();
    }
    bool diskFull() const
    {
        return m_db.diskFull();
    }

    // Accounts
    QList<Account> accounts();
    Account account(qint64 id);
    qint64 accountForKoaId(const QString &koaId);
    qint64 addAccount(const QString &koaId, const QString &email);
    bool removeAccount(qint64 id);
    bool setAccountEmail(qint64 id, const QString &email);
    bool setAccountState(qint64 id, AccountState state, const QString &error);
    bool setAccountSynced(qint64 id, qint64 time);

    // Folders
    QList<Folder> folders(qint64 account);
    Folder folder(qint64 id);
    // Brings the folders of the account in line with the list of the server:
    // adds new ones, updates the others, removes those that are gone with
    // their messages. Roles the server does not name are guessed from the
    // usual names, but a role is given to one folder only.
    bool reconcileFolders(qint64 account, const QList<RemoteFolder> &remote);
    bool setFolderState(qint64 folder, qint64 uidValidity, qint64 uidNext, qint64 highestModSeq);
    bool setFolderBackfill(qint64 folder, qint64 lowestUid);
    bool setFolderSynced(qint64 folder, qint64 time);
    // Whether the folder is fetched in the background.
    bool setFolderSync(qint64 folder, bool sync);
    // UIDVALIDITY changed: forgets every message of the folder.
    bool resetFolder(qint64 folder);

    // Messages
    // Stores the headers; messages whose UID is known are left alone.
    // Returns the rows of the new messages in newRows, if given.
    // Removes the files of the messages that left the database since the
    // last call.
    void removeFilesOfGone();
    // Messages with a UID below newFrom were there before and are not news.
    bool addMessages(qint64 folder, const QList<Header> &headers, QList<qint64> *newRows = nullptr, qint64 newFrom = 0);
    // Flags as the server has them. Messages with waiting operations keep
    // their local flags.
    bool setFlags(qint64 folder, const QHash<qint64, int> &flagsByUid);
    bool removeUids(qint64 folder, const QList<qint64> &uids);
    QList<qint64> uids(qint64 folder);
    // The rows of the messages with these UIDs, newest first.
    QList<qint64> rowsForUids(qint64 folder, const QList<qint64> &uids);
    bool queueSearch(qint64 folder, const QString &text);
    qint64 highestUid(qint64 folder);
    // Messages without text, newest first: received after `since`, not
    // larger than `maxTextBytes` of text.
    QList<BodyRequest> messagesWithoutBody(qint64 folder, qint64 since, qint64 maxTextBytes, int limit);
    BodyRequest bodyRequest(qint64 message);
    bool setBody(qint64 message, const QString &plain, const QString &html, const QString &preview);
    bool setBodyEmpty(qint64 message);
    QList<Part> parts(qint64 message);
    bool setPartLocal(qint64 message, const QString &partId, bool local);
    // Counts total and unread again and writes them to the folder.
    bool updateCounts(qint64 folder);

    MessageRef messageRef(qint64 message);
    // The folder of the account with this role, 0 if it has none.
    qint64 folderByRole(qint64 account, FolderRole role);

    // What the user does: changed here at once and queued for the server.
    // The folders that look different now are added to `folders`.
    bool queueFlags(const QList<qint64> &messages, int set, int clear, QSet<qint64> *folders);
    bool queueMove(const QList<qint64> &messages, qint64 target, QSet<qint64> *folders);
    // Removes the messages for good.
    bool queueExpunge(const QList<qint64> &messages, QSet<qint64> *folders);
    bool queueFetch(OperationKind kind, qint64 message, const QString &partId);
    // The queue of an account, oldest first.
    QList<Operation> operations(qint64 account);
    bool hasOperations(qint64 account);
    // The server did them (or will never do them).
    bool finishOperations(const QList<Operation> &operations);
    // A move arrived: newUid is the UID in the target folder, 0 if the
    // server did not say.
    bool moveDone(const Operation &operation, qint64 newUid);
    // A run failed: counts the try; operations tried too often are given up.
    bool operationsFailed(qint64 account);
    // Removes the waiting fetches of the account and returns them.
    QList<Operation> takeFetches(qint64 account);
    // UIDs of the folder that are on their way out of it: not to be fetched
    // again.
    QSet<qint64> leavingUids(qint64 folder);

    // Messages written here
    // The folder for messages waiting to be sent; made when first asked for.
    qint64 outbox(qint64 account);
    // Stores a message the server does not know, with its source and text.
    // files: its attachments (kept as local parts). Returns the row, 0 on
    // failure.
    struct LocalFile {
        QString path;
        QString name;
        QString type;
        qint64 size = 0;
    };
    qint64 addLocal(qint64 folder, const Header &header, const QByteArray &raw, const QString &plain, const QString &preview, const QList<LocalFile> &files);
    QByteArray raw(qint64 message);
    bool removeLocal(qint64 message);
    // Uploaded: the server knows it as `uid` now; its source is dropped.
    // `folder` is where it was uploaded to: a message thrown away while it
    // was on its way is removed there again.
    bool localUploaded(qint64 message, qint64 uid, qint64 folder);
    // Sent: from the outbox to `folder`, to be uploaded there.
    bool localSent(qint64 message, qint64 folder);
    bool queueAppend(qint64 message);
    // original: the message answered or forwarded (0 for none); how:
    // "reply" or "forward".
    bool queueSend(qint64 message, qint64 original, const QString &how);
    bool setOperationError(qint64 operation, const QString &error);
    // Messages of the outboxes that could not be sent, with the reason.
    QString sendError(qint64 message);

    // Space: bytes of the texts kept, and the parts kept as files (message,
    // part id, file name), oldest messages first.
    qint64 bodyBytes();
    struct LocalPart {
        qint64 message = 0;
        QString partId;
        QString name;
    };
    QList<LocalPart> localParts(int limit);
    // Forgets the texts of the oldest messages until `bytes` are freed; they
    // come back when the messages are opened. Messages written here keep
    // theirs. Returns the bytes freed.
    qint64 dropOldBodies(qint64 bytes);

    // New messages nobody was told about yet, for the notifications.
    struct Unnotified {
        qint64 message = 0;
        qint64 folder = 0;
        qint64 thread = 0;
        QString senderName;
        QString senderAddress;
        QString subject;
        QString preview;
    };
    QList<Unnotified> takeUnnotified(qint64 account);
    // Marks every message of the folder as told about (first run, folders
    // that do not notify).
    bool markNotified(qint64 folder);

private:
    qint64 threadFor(qint64 account, const Header &header);
    bool addOperation(qint64 account, OperationKind kind, qint64 folder, qint64 uid, qint64 message, qint64 arg, const QString &text = QString());
    void indexMessage(qint64 row, const Header &header, const QString &body);

    Database m_db;
};

}
