// SPDX-FileCopyrightText: 2026 masterxq
// SPDX-License-Identifier: GPL-3.0-or-later

#include "schema.h"
#include "store.h"
#include "testutil.h"

#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QTemporaryDir>
#include <QTest>

#include <memory>

using namespace Postling;
using namespace TestUtil;

namespace
{

Part textPart(const QString &id, qint64 size = 100)
{
    Part p;
    p.partId = id;
    p.type = QStringLiteral("text/plain");
    p.charset = QStringLiteral("utf-8");
    p.encoding = QStringLiteral("7bit");
    p.size = size;
    p.kind = Part::TextBody;
    return p;
}

Part htmlPart(const QString &id, qint64 size = 100)
{
    Part p = textPart(id, size);
    p.type = QStringLiteral("text/html");
    p.kind = Part::HtmlBody;
    return p;
}

Part attachment(const QString &id, const QString &name, qint64 size = 1000)
{
    Part p;
    p.partId = id;
    p.type = QStringLiteral("application/pdf");
    p.name = name;
    p.encoding = QStringLiteral("base64");
    p.size = size;
    p.kind = Part::Attachment;
    return p;
}

Part inlineImage(const QString &id, const QString &cid)
{
    Part p;
    p.partId = id;
    p.type = QStringLiteral("image/png");
    p.contentId = cid;
    p.encoding = QStringLiteral("base64");
    p.size = 500;
    p.kind = Part::InlineImage;
    return p;
}

Header header(qint64 uid, const QString &subject, const QString &messageId = QString(), const QString &inReplyTo = QString(),
              const QStringList &references = {}, qint64 date = 1700000000)
{
    Header h;
    h.uid = uid;
    h.subject = subject;
    h.messageId = messageId;
    h.inReplyTo = inReplyTo;
    h.references = references;
    h.senderName = QStringLiteral("Bea Example");
    h.senderAddress = QStringLiteral("bea@example.org");
    h.recipients = QStringLiteral("anna@example.org");
    h.date = date;
    h.received = date;
    h.size = 1234;
    return h;
}

Store::RemoteFolder remote(const QString &path, FolderRole role = FolderRole::None, bool selectable = true, bool subscribed = true)
{
    Store::RemoteFolder r;
    r.path = path;
    r.delimiter = QStringLiteral(".");
    r.role = role;
    r.selectable = selectable;
    r.subscribed = subscribed;
    return r;
}

}

class StoreTest : public QObject
{
    Q_OBJECT

private:
    QTemporaryDir m_dir;
    std::unique_ptr<Store> m_store;
    int m_n = 0;
    qint64 m_account = 0;
    qint64 m_inbox = 0;
    qint64 m_archive = 0;
    qint64 m_trash = 0;

    Database &db()
    {
        return m_store->database();
    }

    // INBOX, Archive, Trash of a new account.
    void standardAccount()
    {
        m_account = m_store->addAccount(QStringLiteral("koa-1"), QStringLiteral("anna@example.org"));
        QVERIFY(m_account);
        QVERIFY(m_store->reconcileFolders(m_account, {remote(QStringLiteral("INBOX")), remote(QStringLiteral("Archive")), remote(QStringLiteral("Trash"))}));
        m_inbox = folderId(*m_store, m_account, QStringLiteral("INBOX"));
        m_archive = folderId(*m_store, m_account, QStringLiteral("Archive"));
        m_trash = folderId(*m_store, m_account, QStringLiteral("Trash"));
        QVERIFY(m_inbox && m_archive && m_trash);
    }

    qint64 add(qint64 folder, const Header &h)
    {
        QList<qint64> rows;
        if (!m_store->addMessages(folder, {h}, &rows) || rows.size() != 1) {
            return 0;
        }
        return rows.first();
    }

    // A message the server does not know (uid NULL), as an unsent draft.
    qint64 addLocalOnly(qint64 folder)
    {
        Statement q(db(), "INSERT INTO message (folder, uid, thread, subject) VALUES (?, NULL, 999, 'local')");
        q.bind(1, folder);
        return q.run() ? db().lastInsertId() : 0;
    }

    QList<Store::Operation> ops()
    {
        return m_store->operations(m_account);
    }

    qint64 uidOf(qint64 message)
    {
        return scalar(db(), "SELECT COALESCE(uid, -1) FROM message WHERE id = ?", {message});
    }

    qint64 folderOf(qint64 message)
    {
        return scalar(db(), "SELECT folder FROM message WHERE id = ?", {message});
    }

    qint64 pendingOf(qint64 message)
    {
        return scalar(db(), "SELECT pending FROM message WHERE id = ?", {message});
    }

    qint64 flagsOf(qint64 message)
    {
        return scalar(db(), "SELECT flags FROM message WHERE id = ?", {message});
    }

    QString plainOfRow(qint64 message)
    {
        return text(db(), "SELECT plain FROM body WHERE message = ?", {message});
    }

    bool exists(qint64 message)
    {
        return scalar(db(), "SELECT COUNT(*) FROM message WHERE id = ?", {message}) == 1;
    }

private Q_SLOTS:
    void initTestCase()
    {
        QVERIFY(m_dir.isValid());
        qputenv("XDG_CACHE_HOME", m_dir.filePath(QStringLiteral("cache")).toUtf8());
    }

    void init()
    {
        m_store = std::make_unique<Store>();
        QString error;
        QVERIFY2(m_store->open(m_dir.filePath(QStringLiteral("db%1/mail.db").arg(++m_n)), &error), qPrintable(error));
        m_account = m_inbox = m_archive = m_trash = 0;
    }

    void cleanup()
    {
        m_store.reset();
    }

    void openCreatesAndChecksVersion()
    {
        QCOMPARE(Schema::version(db()), SchemaVersion);
        QCOMPARE(text(db(), "PRAGMA journal_mode"), QStringLiteral("wal"));
        QCOMPARE(scalar(db(), "PRAGMA foreign_keys"), 1);
        const QString path = m_dir.filePath(QStringLiteral("db%1/mail.db").arg(m_n));
        m_store.reset();

        // Opening again keeps what is there.
        {
            Store again;
            QString error;
            QVERIFY2(again.open(path, &error), qPrintable(error));
            QCOMPARE(again.addAccount(QStringLiteral("k"), QStringLiteral("a@b")), 1);
            QVERIFY(again.database().exec("PRAGMA user_version = 2"));
        }
        // A database of a newer build is refused, not overwritten.
        Store newer;
        QString error;
        QVERIFY(!newer.open(path, &error));
        QVERIFY(error.contains(QLatin1String("version 2")));
        m_store = std::make_unique<Store>();
        QVERIFY(m_store->open(m_dir.filePath(QStringLiteral("db%1/mail.db").arg(++m_n)), &error));
    }

    void accounts()
    {
        const qint64 a = m_store->addAccount(QStringLiteral("koa-a"), QStringLiteral("a@example.org"));
        const qint64 b = m_store->addAccount(QStringLiteral("koa-b"), QStringLiteral("b@example.org"));
        QVERIFY(a && b && a != b);
        QCOMPARE(m_store->addAccount(QStringLiteral("koa-a"), QStringLiteral("again@example.org")), 0);
        QCOMPARE(m_store->accountForKoaId(QStringLiteral("koa-b")), b);
        QCOMPARE(m_store->accountForKoaId(QStringLiteral("nobody")), 0);
        const QList<Store::Account> list = m_store->accounts();
        QCOMPARE(list.size(), 2);
        QCOMPARE(list.at(0).id, a);
        QCOMPARE(list.at(1).email, QStringLiteral("b@example.org"));

        QVERIFY(m_store->setAccountState(a, AccountState::LoginFailed, QStringLiteral("refused")));
        QCOMPARE(m_store->account(a).state, AccountState::LoginFailed);
        QCOMPARE(m_store->account(a).error, QStringLiteral("refused"));
        QVERIFY(m_store->setAccountSynced(a, 1234));
        QCOMPARE(m_store->account(a).state, AccountState::Ok);
        QVERIFY(m_store->account(a).error.isEmpty());
        QCOMPARE(m_store->account(a).lastSync, 1234);
        QVERIFY(m_store->setAccountEmail(a, QStringLiteral("new@example.org")));
        QCOMPARE(m_store->account(a).email, QStringLiteral("new@example.org"));
    }

    void removeAccountRemovesEverything()
    {
        standardAccount();
        Header h = header(1, QStringLiteral("Pineapple"), QStringLiteral("m1@x"));
        h.parts = {textPart(QStringLiteral("1")), attachment(QStringLiteral("2"), QStringLiteral("a.pdf"))};
        const qint64 m = add(m_inbox, h);
        QVERIFY(m_store->setBody(m, QStringLiteral("text"), QString(), QStringLiteral("text")));
        QVERIFY(m_store->queueFlags({m}, Flagged, 0, nullptr));
        QCOMPARE(search(db(), QStringLiteral("pineapple")), QList<qint64>{m});

        QVERIFY(m_store->removeAccount(m_account));
        for (const char *sql : {"SELECT COUNT(*) FROM folder", "SELECT COUNT(*) FROM message", "SELECT COUNT(*) FROM part", "SELECT COUNT(*) FROM body",
                                "SELECT COUNT(*) FROM operation", "SELECT COUNT(*) FROM thread_ref"}) {
            QVERIFY2(scalar(db(), sql) == 0, sql);
        }
        QVERIFY(search(db(), QStringLiteral("pineapple")).isEmpty());
    }

    void reconcileFoldersRoles()
    {
        m_account = m_store->addAccount(QStringLiteral("koa-1"), QStringLiteral("anna@example.org"));
        Store::RemoteFolder plain = remote(QStringLiteral("NoDelimiter"));
        plain.delimiter.clear();
        QVERIFY(m_store->reconcileFolders(m_account,
                                          {
                                              remote(QStringLiteral("inbox")),
                                              remote(QStringLiteral("Sent Items")),
                                              remote(QStringLiteral("Gesendet")),
                                              remote(QStringLiteral("Trash")),
                                              remote(QStringLiteral("Deleted"), FolderRole::Trash),
                                              remote(QStringLiteral("Junk"), FolderRole::Spam),
                                              remote(QStringLiteral("INBOX.Archiv")),
                                              remote(QStringLiteral("Entwürfe")),
                                              remote(QStringLiteral("Projects"), FolderRole::None, false),
                                              remote(QStringLiteral("Projects.Alpha")),
                                              remote(QStringLiteral("Lists"), FolderRole::None, true, false),
                                              plain,
                                          }));
        QHash<QString, Store::Folder> f;
        for (const Store::Folder &folder : m_store->folders(m_account)) {
            f.insert(folder.path, folder);
        }
        QCOMPARE(f.size(), 12);
        QCOMPARE(f[QStringLiteral("inbox")].role, FolderRole::Inbox);
        QVERIFY(f[QStringLiteral("inbox")].notify);
        QVERIFY(f[QStringLiteral("inbox")].sync);
        // Guessed from the name, but only for the first folder of that name in
        // the list.
        QCOMPARE(f[QStringLiteral("Sent Items")].role, FolderRole::Sent);
        QCOMPARE(f[QStringLiteral("Gesendet")].role, FolderRole::None);
        // SPECIAL-USE wins over the guess.
        QCOMPARE(f[QStringLiteral("Deleted")].role, FolderRole::Trash);
        QCOMPARE(f[QStringLiteral("Trash")].role, FolderRole::None);
        QCOMPARE(f[QStringLiteral("Junk")].role, FolderRole::Spam);
        QCOMPARE(f[QStringLiteral("INBOX.Archiv")].role, FolderRole::Archive);
        QCOMPARE(f[QStringLiteral("INBOX.Archiv")].name, QStringLiteral("Archiv"));
        QCOMPARE(f[QStringLiteral("Entwürfe")].role, FolderRole::Drafts);
        // Spam and trash are not kept up to date in the background.
        QVERIFY(!f[QStringLiteral("Deleted")].sync);
        QVERIFY(!f[QStringLiteral("Junk")].sync);
        QVERIFY(f[QStringLiteral("Trash")].sync);
        QVERIFY(!f[QStringLiteral("Projects")].selectable);
        QVERIFY(!f[QStringLiteral("Projects")].sync);
        QCOMPARE(f[QStringLiteral("Projects.Alpha")].name, QStringLiteral("Alpha"));
        QVERIFY(f[QStringLiteral("Projects.Alpha")].sync);
        QVERIFY(!f[QStringLiteral("Projects.Alpha")].notify);
        QVERIFY(!f[QStringLiteral("Lists")].subscribed);
        QVERIFY(!f[QStringLiteral("Lists")].sync);
        QCOMPARE(f[QStringLiteral("NoDelimiter")].name, QStringLiteral("NoDelimiter"));

        // Each role once.
        const QStringList roles = rows(db(), "SELECT role, COUNT(*) FROM folder WHERE role != 0 GROUP BY role HAVING COUNT(*) > 1", 2);
        QVERIFY2(roles.isEmpty(), qPrintable(roles.join(QLatin1Char(' '))));
        QCOMPARE(m_store->folderByRole(m_account, FolderRole::Trash), f[QStringLiteral("Deleted")].id);
        QCOMPARE(m_store->folderByRole(m_account, FolderRole::Outbox), 0);
    }

    void reconcileFoldersUpdatesAndRemoves()
    {
        standardAccount();
        QVERIFY(m_store->reconcileFolders(m_account, {remote(QStringLiteral("INBOX")), remote(QStringLiteral("Old")), remote(QStringLiteral("Lists"))}));
        const qint64 old = folderId(*m_store, m_account, QStringLiteral("Old"));
        const qint64 lists = folderId(*m_store, m_account, QStringLiteral("Lists"));
        QCOMPARE(folderId(*m_store, m_account, QStringLiteral("Archive")), 0);
        QVERIFY(old && lists);
        // The outbox is not on the server and must survive.
        Statement outbox(db(), "INSERT INTO folder (account, path, name, role, sync) VALUES (?, 'Outbox', 'Outbox', 7, 0)");
        outbox.bind(1, m_account);
        QVERIFY(outbox.run());

        Header h = header(1, QStringLiteral("Watermelon"), QStringLiteral("old-1@x"));
        h.parts = {textPart(QStringLiteral("1"))};
        const qint64 m = add(old, h);
        QVERIFY(m_store->setBody(m, QStringLiteral("kiwi"), QString(), QStringLiteral("kiwi")));
        QCOMPARE(search(db(), QStringLiteral("kiwi")), QList<qint64>{m});

        QVERIFY(m_store->reconcileFolders(m_account,
                                          {remote(QStringLiteral("INBOX")), remote(QStringLiteral("Lists"), FolderRole::None, true, false), remote(QStringLiteral("New"))}));
        QCOMPARE(folderId(*m_store, m_account, QStringLiteral("Old")), 0);
        QVERIFY(folderId(*m_store, m_account, QStringLiteral("New")));
        QCOMPARE(folderId(*m_store, m_account, QStringLiteral("Lists")), lists);
        QVERIFY(!m_store->folder(lists).subscribed);
        QVERIFY(folderId(*m_store, m_account, QStringLiteral("Outbox")));
        QVERIFY(!exists(m));
        QCOMPARE(scalar(db(), "SELECT COUNT(*) FROM part WHERE message = ?", {m}), 0);
        QCOMPARE(scalar(db(), "SELECT COUNT(*) FROM body WHERE message = ?", {m}), 0);
        QVERIFY(search(db(), QStringLiteral("kiwi")).isEmpty());
        QVERIFY(search(db(), QStringLiteral("watermelon")).isEmpty());
    }

    void reconcileRoleStaysWithItsFolder()
    {
        // ImapRun hands the folders over in the order of a QHash, which
        // differs from process to process. Two folders with a usual trash
        // name must not take the role from each other on every run.
        m_account = m_store->addAccount(QStringLiteral("koa-1"), QStringLiteral("anna@example.org"));
        QVERIFY(m_store->reconcileFolders(m_account, {remote(QStringLiteral("INBOX")), remote(QStringLiteral("Trash")), remote(QStringLiteral("Papierkorb"))}));
        const qint64 trash = folderId(*m_store, m_account, QStringLiteral("Trash"));
        QCOMPARE(m_store->folderByRole(m_account, FolderRole::Trash), trash);
        QVERIFY(m_store->reconcileFolders(m_account, {remote(QStringLiteral("Papierkorb")), remote(QStringLiteral("Trash")), remote(QStringLiteral("INBOX"))}));
        QCOMPARE(m_store->folderByRole(m_account, FolderRole::Trash), trash);
    }

    void addMessagesKeepsKnownUids()
    {
        standardAccount();
        Header h1 = header(10, QStringLiteral("First"), QStringLiteral("a@x"));
        h1.parts = {textPart(QStringLiteral("1")), attachment(QStringLiteral("2"), QStringLiteral("x.pdf")), attachment(QStringLiteral("3"), QStringLiteral("y.pdf")),
                    inlineImage(QStringLiteral("4"), QStringLiteral("img@x"))};
        h1.flags = Seen | Flagged;
        // Null strings for NOT NULL columns must not fail the insert.
        Header h2;
        h2.uid = 11;
        QList<qint64> rows1;
        QVERIFY(m_store->addMessages(m_inbox, {h1, h2}, &rows1));
        QCOMPARE(rows1.size(), 2);

        Header changed = h1;
        changed.subject = QStringLiteral("Changed");
        changed.flags = 0;
        QList<qint64> rows2;
        QVERIFY(m_store->addMessages(m_inbox, {changed, header(12, QStringLiteral("Third"))}, &rows2));
        QCOMPARE(rows2.size(), 1);
        QCOMPARE(text(db(), "SELECT subject FROM message WHERE id = ?", {rows1.at(0)}), QStringLiteral("First"));
        QCOMPARE(flagsOf(rows1.at(0)), qint64(Seen | Flagged));
        QCOMPARE(scalar(db(), "SELECT COUNT(*) FROM message WHERE folder = ? AND uid = 10", {m_inbox}), 1);
        QCOMPARE(m_store->uids(m_inbox), (QList<qint64>{10, 11, 12}));
        QCOMPARE(m_store->highestUid(m_inbox), 12);
        QCOMPARE(m_store->highestUid(m_archive), 0);

        // The same UID in another folder is another message.
        QVERIFY(add(m_archive, header(10, QStringLiteral("Other folder"))));

        // Attachments: only real attachments count, not inline images.
        QCOMPARE(scalar(db(), "SELECT attachments FROM message WHERE id = ?", {rows1.at(0)}), 2);
        QCOMPARE(scalar(db(), "SELECT attachments FROM message WHERE id = ?", {rows1.at(1)}), 0);
        const QList<Part> parts = m_store->parts(rows1.at(0));
        QCOMPARE(parts.size(), 4);
        QCOMPARE(parts.at(1).name, QStringLiteral("x.pdf"));
        QCOMPARE(parts.at(1).kind, Part::Attachment);
        QCOMPARE(parts.at(1).encoding, QStringLiteral("base64"));
        QCOMPARE(parts.at(1).size, 1000);
        QVERIFY(!parts.at(1).local);
        QCOMPARE(parts.at(3).contentId, QStringLiteral("img@x"));
        QCOMPARE(parts.at(3).kind, Part::InlineImage);

        // Headers are searchable before any text is there.
        QCOMPARE(search(db(), QStringLiteral("first")), QList<qint64>{rows1.at(0)});
        QCOMPARE(search(db(), QStringLiteral("bea")).size(), 3);
    }

    void partsInMessageOrder()
    {
        standardAccount();
        Header h = header(1, QStringLiteral("Many attachments"));
        h.parts.append(textPart(QStringLiteral("1")));
        for (int i = 2; i <= 11; ++i) {
            h.parts.append(attachment(QString::number(i), QStringLiteral("file%1.pdf").arg(i)));
        }
        const qint64 m = add(m_inbox, h);
        QStringList order;
        for (const Part &p : m_store->parts(m)) {
            order.append(p.partId);
        }
        QCOMPARE(order, (QStringList{QStringLiteral("1"), QStringLiteral("2"), QStringLiteral("3"), QStringLiteral("4"), QStringLiteral("5"), QStringLiteral("6"),
                                     QStringLiteral("7"), QStringLiteral("8"), QStringLiteral("9"), QStringLiteral("10"), QStringLiteral("11")}));
    }

    void threads()
    {
        standardAccount();
        // The reply arrives before what it answers.
        const qint64 reply = add(m_inbox, header(2, QStringLiteral("Re: Plan"), QStringLiteral("plan-2@x"), QStringLiteral("plan-1@x"), {QStringLiteral("plan-1@x")}));
        const qint64 start = add(m_inbox, header(1, QStringLiteral("Plan"), QStringLiteral("plan-1@x")));
        // In another folder, only References.
        const qint64 sent = add(m_archive, header(1, QStringLiteral("Re: Re: Plan"), QStringLiteral("plan-3@x"), QString(), {QStringLiteral("plan-1@x"), QStringLiteral("plan-2@x")}));
        const qint64 other = add(m_inbox, header(3, QStringLiteral("Other"), QStringLiteral("other-1@x")));
        const qint64 none1 = add(m_inbox, header(4, QStringLiteral("No ids")));
        const qint64 none2 = add(m_inbox, header(5, QStringLiteral("No ids either")));
        auto thread = [this](qint64 m) {
            return scalar(db(), "SELECT thread FROM message WHERE id = ?", {m});
        };
        QVERIFY(thread(reply) > 0);
        QCOMPARE(thread(start), thread(reply));
        QCOMPARE(thread(sent), thread(reply));
        QVERIFY(thread(other) != thread(reply));
        QVERIFY(thread(none1) != thread(none2));
        QVERIFY(thread(none1) != thread(reply));

        // Two conversations joined by a message that refers to both.
        const qint64 a = add(m_inbox, header(6, QStringLiteral("A"), QStringLiteral("a-1@x")));
        const qint64 b = add(m_inbox, header(7, QStringLiteral("B"), QStringLiteral("b-1@x")));
        const qint64 b2 = add(m_inbox, header(8, QStringLiteral("Re: B"), QStringLiteral("b-2@x"), QStringLiteral("b-1@x")));
        QVERIFY(thread(a) != thread(b));
        const qint64 join = add(m_inbox, header(9, QStringLiteral("Both"), QStringLiteral("j@x"), QStringLiteral("b-2@x"), {QStringLiteral("a-1@x"), QStringLiteral("b-2@x")}));
        QCOMPARE(thread(b), thread(a));
        QCOMPARE(thread(b2), thread(a));
        QCOMPARE(thread(join), thread(a));
        // Later replies to either side land in the joined conversation.
        const qint64 late = add(m_inbox, header(10, QStringLiteral("Re: B"), QStringLiteral("b-3@x"), QStringLiteral("b-1@x")));
        QCOMPARE(thread(late), thread(a));

        // Other accounts have their own conversations.
        const qint64 account2 = m_store->addAccount(QStringLiteral("koa-2"), QStringLiteral("b@example.org"));
        QVERIFY(m_store->reconcileFolders(account2, {remote(QStringLiteral("INBOX"))}));
        const qint64 inbox2 = folderId(*m_store, account2, QStringLiteral("INBOX"));
        const qint64 copy = add(inbox2, header(1, QStringLiteral("Re: Plan"), QStringLiteral("plan-4@x"), QStringLiteral("plan-1@x")));
        QVERIFY(thread(copy) != thread(reply));
    }

    void setFlagsKeepsPendingOnes()
    {
        standardAccount();
        const qint64 m1 = add(m_inbox, header(1, QStringLiteral("One")));
        const qint64 m2 = add(m_inbox, header(2, QStringLiteral("Two")));
        const qint64 m3 = add(m_inbox, header(3, QStringLiteral("Three")));
        QVERIFY(m_store->queueFlags({m2}, Flagged, 0, nullptr));
        QCOMPARE(pendingOf(m2), 1);
        QVERIFY(m_store->setFlags(m_inbox, {{1, Seen}, {2, Seen}, {99, Seen}}));
        QCOMPARE(flagsOf(m1), qint64(Seen));
        QCOMPARE(flagsOf(m2), qint64(Flagged));
        QCOMPARE(flagsOf(m3), 0);
        // Once the server did it, its flags count again.
        QVERIFY(m_store->finishOperations(ops()));
        QCOMPARE(pendingOf(m2), 0);
        QVERIFY(m_store->setFlags(m_inbox, {{2, Seen | Flagged}}));
        QCOMPARE(flagsOf(m2), qint64(Seen | Flagged));
    }

    void removeUidsCleansIndex()
    {
        standardAccount();
        Header h = header(1, QStringLiteral("Raspberry"));
        h.parts = {textPart(QStringLiteral("1"))};
        const qint64 m1 = add(m_inbox, h);
        const qint64 m2 = add(m_inbox, header(2, QStringLiteral("Blueberry")));
        QVERIFY(m_store->setBody(m1, QStringLiteral("strawberry"), QString(), QStringLiteral("strawberry")));
        QVERIFY(m_store->removeUids(m_inbox, {1, 77}));
        QVERIFY(!exists(m1));
        QVERIFY(exists(m2));
        QVERIFY(search(db(), QStringLiteral("raspberry")).isEmpty());
        QVERIFY(search(db(), QStringLiteral("strawberry")).isEmpty());
        QCOMPARE(search(db(), QStringLiteral("blueberry")), QList<qint64>{m2});
        QCOMPARE(scalar(db(), "SELECT COUNT(*) FROM body"), 0);
        QCOMPARE(scalar(db(), "SELECT COUNT(*) FROM part"), 0);
        QVERIFY2(db().exec("INSERT INTO search (search) VALUES ('integrity-check')"), qPrintable(db().errorText()));
    }

    void messagesWithoutBody()
    {
        standardAccount();
        const qint64 now = QDateTime::currentSecsSinceEpoch();
        const qint64 day = 86400;
        auto msg = [&](qint64 uid, qint64 age, const QList<Part> &parts) {
            Header h = header(uid, QStringLiteral("m%1").arg(uid), QString(), QString(), {}, now - age);
            h.parts = parts;
            return add(m_inbox, h);
        };
        const qint64 a = msg(1, day, {textPart(QStringLiteral("1"), 100)});
        msg(2, 2 * day, {textPart(QStringLiteral("1"), 300 * 1024)}); // too much text
        msg(3, 200 * day, {textPart(QStringLiteral("1"))}); // too old
        const qint64 d = msg(4, 3 * day, {}); // nothing to show
        const qint64 e = msg(5, 4 * day, {textPart(QStringLiteral("1"))});
        QVERIFY(m_store->setBody(e, QStringLiteral("x"), QString(), QStringLiteral("x")));
        msg(6, 5 * day, {textPart(QStringLiteral("1.1"), 100 * 1024), htmlPart(QStringLiteral("1.2"), 200 * 1024)}); // both together too large
        const qint64 g = msg(7, day / 2, {textPart(QStringLiteral("1"), 1000), attachment(QStringLiteral("2"), QStringLiteral("big.pdf"), 10 * 1024 * 1024)});
        const qint64 h = msg(8, day / 4, {textPart(QStringLiteral("1"))});
        QVERIFY(m_store->setBodyEmpty(h));
        // Moved away here: no UID.
        const qint64 moving = msg(9, day / 8, {textPart(QStringLiteral("1"))});
        QVERIFY(m_store->queueMove({moving}, m_archive, nullptr));
        QVERIFY(m_store->queueMove({moving}, m_inbox, nullptr));
        QCOMPARE(folderOf(moving), m_inbox);
        QCOMPARE(uidOf(moving), -1);

        const QList<Store::BodyRequest> all = m_store->messagesWithoutBody(m_inbox, now - 90 * day, 256 * 1024, 100);
        QList<qint64> got;
        for (const Store::BodyRequest &r : all) {
            got.append(r.message);
        }
        QCOMPARE(got, (QList<qint64>{g, a, d}));
        QCOMPARE(all.at(0).uid, 7);
        QCOMPARE(all.at(0).parts.size(), 1);
        QCOMPARE(all.at(0).parts.at(0).partId, QStringLiteral("1"));
        QVERIFY(all.at(2).parts.isEmpty());

        const QList<Store::BodyRequest> two = m_store->messagesWithoutBody(m_inbox, now - 90 * day, 256 * 1024, 2);
        QCOMPARE(two.size(), 2);
        QCOMPARE(two.at(1).message, a);

        const Store::BodyRequest r = m_store->bodyRequest(g);
        QCOMPARE(r.uid, 7);
        QCOMPARE(r.parts.size(), 1);
        QCOMPARE(m_store->bodyRequest(moving).message, 0);
    }

    void setBodyAndSearch()
    {
        standardAccount();
        Header h = header(1, QStringLiteral("Quarterly report"));
        h.senderName = QStringLiteral("Jörg Müller");
        h.senderAddress = QStringLiteral("joerg@example.net");
        h.cc = QStringLiteral("Dora <dora@example.org>");
        h.parts = {textPart(QStringLiteral("1"))};
        const qint64 m = add(m_inbox, h);
        QCOMPARE(search(db(), QStringLiteral("jorg")), QList<qint64>{m});
        QCOMPARE(search(db(), QStringLiteral("muller")), QList<qint64>{m});
        QCOMPARE(search(db(), QStringLiteral("dora")), QList<qint64>{m});
        QVERIFY(search(db(), QStringLiteral("pineapple")).isEmpty());

        QVERIFY(m_store->setBody(m, QStringLiteral("We grow pineapples in Zürich."), QStringLiteral("<p>We grow</p>"), QStringLiteral("We grow pineapples")));
        QCOMPARE(scalar(db(), "SELECT body_state FROM message WHERE id = ?", {m}), qint64(BodyState::Loaded));
        QCOMPARE(text(db(), "SELECT preview FROM message WHERE id = ?", {m}), QStringLiteral("We grow pineapples"));
        QCOMPARE(text(db(), "SELECT html FROM body WHERE message = ?", {m}), QStringLiteral("<p>We grow</p>"));
        QCOMPARE(search(db(), QStringLiteral("pineapples")), QList<qint64>{m});
        QCOMPARE(search(db(), QStringLiteral("pin*")), QList<qint64>{m});
        QCOMPARE(search(db(), QStringLiteral("zurich")), QList<qint64>{m});
        // The headers stay in the index.
        QCOMPARE(search(db(), QStringLiteral("quarterly")), QList<qint64>{m});
        QCOMPARE(search(db(), QStringLiteral("dora")), QList<qint64>{m});

        // A second text replaces the first, also in the index.
        QVERIFY(m_store->setBody(m, QStringLiteral("Bananas now."), QString(), QStringLiteral("Bananas now.")));
        QVERIFY(search(db(), QStringLiteral("pineapples")).isEmpty());
        QCOMPARE(search(db(), QStringLiteral("bananas")), QList<qint64>{m});
        QCOMPARE(scalar(db(), "SELECT COUNT(*) FROM body WHERE message = ?", {m}), 1);
        QVERIFY(text(db(), "SELECT html FROM body WHERE message = ?", {m}).isNull());

        QVERIFY(m_store->setBodyEmpty(add(m_inbox, header(2, QStringLiteral("Empty")))));
        QCOMPARE(scalar(db(), "SELECT COUNT(*) FROM message WHERE body_state = 2"), 1);

        QVERIFY(m_store->queueExpunge({m}, nullptr));
        QVERIFY(search(db(), QStringLiteral("bananas")).isEmpty());
        QVERIFY(search(db(), QStringLiteral("quarterly")).isEmpty());
        QVERIFY2(db().exec("INSERT INTO search (search) VALUES ('integrity-check')"), qPrintable(db().errorText()));
    }

    void updateCounts()
    {
        standardAccount();
        Header h = header(1, QStringLiteral("a"));
        add(m_inbox, h);
        h = header(2, QStringLiteral("b"));
        h.flags = Seen;
        add(m_inbox, h);
        h = header(3, QStringLiteral("c"));
        h.flags = Flagged;
        add(m_inbox, h);
        QCOMPARE(scalar(db(), "SELECT total FROM folder WHERE id = ?", {m_inbox}), 0);
        QVERIFY(m_store->updateCounts(m_inbox));
        QCOMPARE(scalar(db(), "SELECT total FROM folder WHERE id = ?", {m_inbox}), 3);
        QCOMPARE(scalar(db(), "SELECT unread FROM folder WHERE id = ?", {m_inbox}), 2);
        QVERIFY(m_store->removeUids(m_inbox, {1}));
        QVERIFY(m_store->updateCounts(m_inbox));
        QCOMPARE(scalar(db(), "SELECT total FROM folder WHERE id = ?", {m_inbox}), 2);
        QCOMPARE(scalar(db(), "SELECT unread FROM folder WHERE id = ?", {m_inbox}), 1);
    }

    void unnotified()
    {
        standardAccount();
        const qint64 now = QDateTime::currentSecsSinceEpoch();
        Header h = header(1, QStringLiteral("New one"), QString(), QString(), {}, now - 10);
        h.parts = {textPart(QStringLiteral("1"))};
        const qint64 m1 = add(m_inbox, h);
        QVERIFY(m_store->setBody(m1, QStringLiteral("Hello"), QString(), QStringLiteral("Hello")));
        h = header(2, QStringLiteral("Read already"), QString(), QString(), {}, now - 20);
        h.flags = Seen;
        add(m_inbox, h);
        const qint64 m0 = add(m_inbox, header(3, QStringLiteral("Older new one"), QString(), QString(), {}, now - 30));
        add(m_archive, header(1, QStringLiteral("Not a notifying folder")));

        const QList<Store::Unnotified> first = m_store->takeUnnotified(m_account);
        QCOMPARE(first.size(), 2);
        QCOMPARE(first.at(0).message, m0); // oldest first
        QCOMPARE(first.at(1).message, m1);
        QCOMPARE(first.at(1).subject, QStringLiteral("New one"));
        QCOMPARE(first.at(1).senderName, QStringLiteral("Bea Example"));
        QCOMPARE(first.at(1).senderAddress, QStringLiteral("bea@example.org"));
        QCOMPARE(first.at(1).preview, QStringLiteral("Hello"));
        QCOMPARE(first.at(1).folder, m_inbox);
        QVERIFY(m_store->takeUnnotified(m_account).isEmpty());
        QCOMPARE(scalar(db(), "SELECT COUNT(*) FROM message WHERE notified = 0"), 0);

        add(m_inbox, header(4, QStringLiteral("Before the first look")));
        add(m_archive, header(2, QStringLiteral("Archive")));
        QVERIFY(m_store->markNotified(m_inbox));
        QCOMPARE(scalar(db(), "SELECT COUNT(*) FROM message WHERE notified = 0"), 1);
        QVERIFY(m_store->takeUnnotified(m_account).isEmpty());
    }

    void queueFlags()
    {
        standardAccount();
        const qint64 m1 = add(m_inbox, header(1, QStringLiteral("One")));
        Header h = header(2, QStringLiteral("Two"));
        h.flags = Seen;
        const qint64 m2 = add(m_inbox, h);
        const qint64 local = addLocalOnly(m_inbox);
        QVERIFY(m_store->updateCounts(m_inbox));
        QCOMPARE(scalar(db(), "SELECT unread FROM folder WHERE id = ?", {m_inbox}), 2);

        QSet<qint64> folders;
        QVERIFY(m_store->queueFlags({m1, m2, local, 12345}, Seen, 0, &folders));
        QCOMPARE(folders, QSet<qint64>{m_inbox});
        QCOMPARE(flagsOf(m1), qint64(Seen));
        QCOMPARE(pendingOf(m1), 1);
        QCOMPARE(pendingOf(m2), 0);
        // Only here: no operation for a message the server does not know.
        QCOMPARE(flagsOf(local), qint64(Seen));
        QCOMPARE(pendingOf(local), 0);
        QCOMPARE(scalar(db(), "SELECT unread FROM folder WHERE id = ?", {m_inbox}), 0);
        QList<Store::Operation> list = ops();
        QCOMPARE(list.size(), 1);
        QCOMPARE(list.at(0).kind, OperationKind::StoreFlags);
        QCOMPARE(list.at(0).message, m1);
        QCOMPARE(list.at(0).folder, m_inbox);
        QCOMPARE(list.at(0).uid, 1);
        QCOMPARE(list.at(0).arg, qint64(Seen) << 16);

        QVERIFY(m_store->queueFlags({m1}, Flagged, Seen, nullptr));
        QCOMPARE(flagsOf(m1), qint64(Flagged));
        QCOMPARE(pendingOf(m1), 2);
        list = ops();
        QCOMPARE(list.size(), 2);
        QCOMPARE(list.at(1).arg, (qint64(Flagged) << 16) | Seen);
        QVERIFY(m_store->hasOperations(m_account));

        // Nothing changes: nothing queued.
        folders.clear();
        QVERIFY(m_store->queueFlags({m1}, Flagged, 0, &folders));
        QVERIFY(folders.isEmpty());
        QCOMPARE(ops().size(), 2);
    }

    void queueMove()
    {
        standardAccount();
        const qint64 m1 = add(m_inbox, header(5, QStringLiteral("One")));
        const qint64 m2 = add(m_inbox, header(6, QStringLiteral("Two")));
        QVERIFY(m_store->updateCounts(m_inbox));
        QSet<qint64> folders;
        QVERIFY(m_store->queueMove({m1}, m_archive, &folders));
        QCOMPARE(folders, (QSet<qint64>{m_inbox, m_archive}));
        QCOMPARE(folderOf(m1), m_archive);
        QCOMPARE(uidOf(m1), -1);
        QCOMPARE(pendingOf(m1), 1);
        QCOMPARE(scalar(db(), "SELECT total FROM folder WHERE id = ?", {m_inbox}), 1);
        QCOMPARE(scalar(db(), "SELECT total FROM folder WHERE id = ?", {m_archive}), 1);
        const QList<Store::Operation> list = ops();
        QCOMPARE(list.size(), 1);
        QCOMPARE(list.at(0).kind, OperationKind::Move);
        QCOMPARE(list.at(0).folder, m_inbox);
        QCOMPARE(list.at(0).uid, 5);
        QCOMPARE(list.at(0).arg, m_archive);
        QCOMPARE(m_store->leavingUids(m_inbox), QSet<qint64>{5});
        QVERIFY(m_store->leavingUids(m_archive).isEmpty());
        // The UID is free in the source folder, but the next look at it
        // must not fetch the message again.
        QCOMPARE(m_store->uids(m_inbox), QList<qint64>{6});

        // Into the folder it is in, or into another account: nothing.
        QVERIFY(m_store->queueMove({m2}, m_inbox, nullptr));
        const qint64 account2 = m_store->addAccount(QStringLiteral("koa-2"), QStringLiteral("b@example.org"));
        QVERIFY(m_store->reconcileFolders(account2, {remote(QStringLiteral("INBOX"))}));
        QVERIFY(m_store->queueMove({m2}, folderId(*m_store, account2, QStringLiteral("INBOX")), nullptr));
        QCOMPARE(folderOf(m2), m_inbox);
        QCOMPARE(ops().size(), 1);
        QVERIFY(!m_store->queueMove({m2}, 98765, nullptr));
    }

    void queueExpunge()
    {
        standardAccount();
        const qint64 m1 = add(m_inbox, header(7, QStringLiteral("One")));
        const qint64 local = addLocalOnly(m_inbox);
        const qint64 m3 = add(m_inbox, header(8, QStringLiteral("Three")));
        QSet<qint64> folders;
        QVERIFY(m_store->queueExpunge({m1, local}, &folders));
        QCOMPARE(folders, QSet<qint64>{m_inbox});
        QVERIFY(!exists(m1));
        QVERIFY(!exists(local));
        QList<Store::Operation> list = ops();
        QCOMPARE(list.size(), 1);
        QCOMPARE(list.at(0).kind, OperationKind::Expunge);
        QCOMPARE(list.at(0).folder, m_inbox);
        QCOMPARE(list.at(0).uid, 7);
        QCOMPARE(m_store->leavingUids(m_inbox), QSet<qint64>{7});

        // On its way to another folder: the expunge waits for the new UID.
        QVERIFY(m_store->queueMove({m3}, m_archive, nullptr));
        QVERIFY(m_store->queueExpunge({m3}, nullptr));
        list = ops();
        QCOMPARE(list.size(), 3);
        QCOMPARE(list.at(2).kind, OperationKind::Expunge);
        QCOMPARE(list.at(2).folder, m_archive);
        QCOMPARE(list.at(2).uid, 0);
        QCOMPARE(m_store->leavingUids(m_inbox), (QSet<qint64>{7, 8}));
    }

    void moveDoneWithUid()
    {
        standardAccount();
        const qint64 m = add(m_inbox, header(5, QStringLiteral("One")));
        QVERIFY(m_store->queueMove({m}, m_archive, nullptr));
        QVERIFY(m_store->moveDone(ops().at(0), 42));
        QCOMPARE(folderOf(m), m_archive);
        QCOMPARE(uidOf(m), 42);
        QCOMPARE(pendingOf(m), 0);
        QVERIFY(ops().isEmpty());
        QVERIFY(m_store->leavingUids(m_inbox).isEmpty());
    }

    void moveDoneReplacesTwin()
    {
        // A look at the target folder fetched the message before the move
        // was confirmed: one copy must remain, the row the user knows.
        standardAccount();
        const qint64 m = add(m_inbox, header(5, QStringLiteral("One")));
        QVERIFY(m_store->queueMove({m}, m_archive, nullptr));
        const qint64 twin = add(m_archive, header(42, QStringLiteral("One")));
        QVERIFY(twin);
        QVERIFY(m_store->moveDone(ops().at(0), 42));
        QCOMPARE(scalar(db(), "SELECT COUNT(*) FROM message WHERE folder = ?", {m_archive}), 1);
        QCOMPARE(uidOf(m), 42);
        QVERIFY(!exists(twin));
    }

    void moveDoneWithoutUid()
    {
        standardAccount();
        const qint64 m = add(m_inbox, header(5, QStringLiteral("One")));
        QVERIFY(m_store->queueMove({m}, m_archive, nullptr));
        QVERIFY(m_store->moveDone(ops().at(0), 0));
        // The next look at the target brings it back.
        QVERIFY(!exists(m));
        QVERIFY(ops().isEmpty());
    }

    void moveDoneHandsUidToNextStep()
    {
        standardAccount();
        const qint64 m = add(m_inbox, header(5, QStringLiteral("One")));
        QVERIFY(m_store->queueMove({m}, m_archive, nullptr));
        QVERIFY(m_store->queueMove({m}, m_trash, nullptr));
        QCOMPARE(pendingOf(m), 2);
        QList<Store::Operation> list = ops();
        QCOMPARE(list.size(), 2);
        QCOMPARE(list.at(1).folder, m_archive);
        QCOMPARE(list.at(1).uid, 0);
        QVERIFY(m_store->moveDone(list.at(0), 42));
        list = ops();
        QCOMPARE(list.size(), 1);
        QCOMPARE(list.at(0).uid, 42);
        QCOMPARE(m_store->leavingUids(m_archive), QSet<qint64>{42});
        QCOMPARE(folderOf(m), m_trash);
        QCOMPARE(uidOf(m), -1);
        QCOMPARE(pendingOf(m), 1);
        QVERIFY(m_store->moveDone(list.at(0), 77));
        QCOMPARE(folderOf(m), m_trash);
        QCOMPARE(uidOf(m), 77);
        QCOMPARE(pendingOf(m), 0);
        QVERIFY(ops().isEmpty());

        // An expunge after the move gets the UID as well.
        const qint64 n = add(m_inbox, header(6, QStringLiteral("Two")));
        QVERIFY(m_store->queueMove({n}, m_archive, nullptr));
        QVERIFY(m_store->queueExpunge({n}, nullptr));
        QVERIFY(!exists(n));
        QVERIFY(m_store->moveDone(ops().at(0), 43));
        list = ops();
        QCOMPARE(list.size(), 1);
        QCOMPARE(list.at(0).kind, OperationKind::Expunge);
        QCOMPARE(list.at(0).folder, m_archive);
        QCOMPARE(list.at(0).uid, 43);
    }

    void moveDoneWithoutUidDropsNextSteps()
    {
        standardAccount();
        const qint64 m = add(m_inbox, header(5, QStringLiteral("One")));
        QVERIFY(m_store->queueMove({m}, m_archive, nullptr));
        QVERIFY(m_store->queueMove({m}, m_trash, nullptr));
        QVERIFY(m_store->moveDone(ops().at(0), 0));
        QVERIFY(ops().isEmpty());
        QVERIFY(!exists(m));
    }

    void finishOperations()
    {
        standardAccount();
        const qint64 m = add(m_inbox, header(1, QStringLiteral("One")));
        QVERIFY(m_store->queueFlags({m}, Seen, 0, nullptr));
        QVERIFY(m_store->queueFlags({m}, Flagged, 0, nullptr));
        const QList<Store::Operation> list = ops();
        QCOMPARE(pendingOf(m), 2);
        QVERIFY(m_store->finishOperations({list.at(0)}));
        QCOMPARE(pendingOf(m), 1);
        // Finished twice counts once.
        QVERIFY(m_store->finishOperations({list.at(0)}));
        QCOMPARE(pendingOf(m), 1);
        QVERIFY(m_store->finishOperations({list.at(1)}));
        QCOMPARE(pendingOf(m), 0);
        QVERIFY(!m_store->hasOperations(m_account));
        QCOMPARE(flagsOf(m), qint64(Seen | Flagged));
    }

    void operationsFailedGivesUpAfterTwentyTries()
    {
        standardAccount();
        const qint64 star = add(m_inbox, header(1, QStringLiteral("Star")));
        const qint64 moved = add(m_inbox, header(2, QStringLiteral("Moved")));
        const qint64 body = add(m_inbox, header(3, QStringLiteral("Body")));
        QVERIFY(m_store->queueFlags({star}, Flagged, 0, nullptr));
        QVERIFY(m_store->queueMove({moved}, m_archive, nullptr));
        QVERIFY(m_store->queueFetch(OperationKind::FetchBody, body, QString()));
        for (int i = 0; i < 19; ++i) {
            QVERIFY(m_store->operationsFailed(m_account));
        }
        QList<Store::Operation> list = ops();
        QCOMPARE(list.size(), 3);
        QCOMPARE(list.at(0).tries, 19);
        QCOMPARE(list.at(1).tries, 19);
        QCOMPARE(list.at(2).tries, 0);
        QCOMPARE(pendingOf(star), 1);

        QVERIFY(m_store->operationsFailed(m_account));
        list = ops();
        QCOMPARE(list.size(), 1);
        QCOMPARE(list.at(0).kind, OperationKind::FetchBody);
        QCOMPARE(pendingOf(star), 0);
        // The moved message is found again where it came from.
        QVERIFY(!exists(moved));
        QVERIFY(exists(star));
    }

    void fetchesAreTakenOnce()
    {
        standardAccount();
        const qint64 m1 = add(m_inbox, header(1, QStringLiteral("One")));
        const qint64 m2 = add(m_inbox, header(2, QStringLiteral("Two")));
        QVERIFY(m_store->queueFetch(OperationKind::FetchBody, m1, QString()));
        QVERIFY(m_store->queueFetch(OperationKind::FetchBody, m1, QString()));
        QVERIFY(m_store->queueFetch(OperationKind::FetchPart, m1, QStringLiteral("2")));
        QVERIFY(m_store->queueFetch(OperationKind::FetchPart, m1, QStringLiteral("2")));
        QVERIFY(m_store->queueFetch(OperationKind::FetchPart, m1, QStringLiteral("3")));
        QVERIFY(!m_store->queueFetch(OperationKind::FetchBody, 4711, QString()));
        QVERIFY(m_store->queueFlags({m2}, Seen, 0, nullptr));
        QCOMPARE(ops().size(), 4);

        const QList<Store::Operation> fetches = m_store->takeFetches(m_account);
        QCOMPARE(fetches.size(), 3);
        QCOMPARE(fetches.at(0).kind, OperationKind::FetchBody);
        QCOMPARE(fetches.at(1).text, QStringLiteral("2"));
        QCOMPARE(fetches.at(2).text, QStringLiteral("3"));
        QCOMPARE(fetches.at(2).uid, 1);
        QCOMPARE(ops().size(), 1);
        QCOMPARE(ops().at(0).kind, OperationKind::StoreFlags);
        QVERIFY(m_store->takeFetches(m_account).isEmpty());
    }

    void resetFolderKeepsLocalMessages()
    {
        standardAccount();
        add(m_archive, header(1, QStringLiteral("One")));
        add(m_archive, header(2, QStringLiteral("Two")));
        const qint64 moving = add(m_inbox, header(3, QStringLiteral("Moving in")));
        QVERIFY(m_store->queueMove({moving}, m_archive, nullptr));
        QVERIFY(m_store->setFolderState(m_archive, 111, 3, 9));
        QVERIFY(m_store->setFolderBackfill(m_archive, 1));
        QVERIFY(m_store->updateCounts(m_archive));
        QVERIFY(m_store->resetFolder(m_archive));
        QCOMPARE(scalar(db(), "SELECT COUNT(*) FROM message WHERE folder = ?", {m_archive}), 1);
        QVERIFY(exists(moving));
        const Store::Folder f = m_store->folder(m_archive);
        QCOMPARE(f.uidValidity, 0);
        QCOMPARE(f.uidNext, 0);
        QCOMPARE(f.highestModSeq, 0);
        QCOMPARE(f.backfill, 0);
    }

    void outboxAndLocalMessages()
    {
        standardAccount();
        const qint64 outbox = m_store->outbox(m_account);
        QVERIFY(outbox);
        QCOMPARE(m_store->outbox(m_account), outbox);
        QCOMPARE(m_store->folder(outbox).role, FolderRole::Outbox);
        QVERIFY(!m_store->folder(outbox).sync);
        // A folder of the server with the same name is another folder; the
        // outbox survives every look at the folder list.
        QVERIFY(m_store->reconcileFolders(m_account, {remote(QStringLiteral("INBOX")), remote(QStringLiteral("Outbox")), remote(QStringLiteral("Archive"))}));
        QCOMPARE(m_store->outbox(m_account), outbox);
        QVERIFY(folderId(*m_store, m_account, QStringLiteral("Outbox")) != outbox);
        QVERIFY(!m_store->setFolderSync(outbox, true) || !m_store->folder(outbox).sync);

        Header h = header(0, QStringLiteral("Re: Plan"), QStringLiteral("local-1@example.org"), QStringLiteral("plan-1@x"));
        h.flags = Seen;
        const qint64 plan = add(m_inbox, header(3, QStringLiteral("Plan"), QStringLiteral("plan-1@x")));
        const qint64 row = m_store->addLocal(outbox, h, QByteArray("Subject: Re: Plan\r\n\r\nmango\r\n"), QStringLiteral("mango"), QStringLiteral("mango"),
                                             {{QStringLiteral("/tmp/a.pdf"), QStringLiteral("a.pdf"), QStringLiteral("application/pdf"), 1234},
                                              {QStringLiteral("/tmp/b.png"), QStringLiteral("b.png"), QStringLiteral("image/png"), 99}});
        QVERIFY(row);
        QCOMPARE(uidOf(row), -1);
        QCOMPARE(m_store->raw(row), QByteArray("Subject: Re: Plan\r\n\r\nmango\r\n"));
        QCOMPARE(scalar(db(), "SELECT thread FROM message WHERE id = ?", {row}), scalar(db(), "SELECT thread FROM message WHERE id = ?", {plan}));
        QCOMPARE(scalar(db(), "SELECT body_state FROM message WHERE id = ?", {row}), qint64(BodyState::Loaded));
        QCOMPARE(scalar(db(), "SELECT notified FROM message WHERE id = ?", {row}), 1);
        QCOMPARE(scalar(db(), "SELECT attachments FROM message WHERE id = ?", {row}), 2);
        QCOMPARE(plainOfRow(row), QStringLiteral("mango"));
        QCOMPARE(rows(db(), "SELECT part_id, name, size, kind, local FROM part WHERE message = ? ORDER BY part_id", 5, {row}),
                 (QStringList{QStringLiteral("L1|a.pdf|1234|3|1"), QStringLiteral("L2|b.png|99|3|1")}));
        QCOMPARE(search(db(), QStringLiteral("mango")), QList<qint64>{row});
        QCOMPARE(scalar(db(), "SELECT total FROM folder WHERE id = ?", {outbox}), 1);
        for (const Store::Unnotified &u : m_store->takeUnnotified(m_account)) {
            QVERIFY(u.message != row);
        }

        // Sending: tries are counted by the send itself, never given up.
        QVERIFY(m_store->queueSend(row, plan, QStringLiteral("reply")));
        const Store::Operation send = ops().at(0);
        QCOMPARE(send.kind, OperationKind::Send);
        QCOMPARE(send.arg, plan);
        QCOMPARE(send.text, QStringLiteral("reply"));
        QCOMPARE(send.uid, 0);
        QVERIFY(m_store->setOperationError(send.id, QStringLiteral("refused")));
        QCOMPARE(m_store->sendError(row), QStringLiteral("refused"));
        for (int i = 0; i < 25; ++i) {
            QVERIFY(m_store->operationsFailed(m_account));
        }
        QCOMPARE(ops().size(), 1);
        QCOMPARE(ops().at(0).tries, 1);
        QVERIFY(exists(row));

        // Sent: into the folder of sent messages, read, to be uploaded.
        QVERIFY(m_store->finishOperations(ops()));
        QVERIFY(m_store->localSent(row, m_archive));
        QCOMPARE(folderOf(row), m_archive);
        QCOMPARE(flagsOf(row), qint64(Seen));
        QCOMPARE(scalar(db(), "SELECT total FROM folder WHERE id = ?", {outbox}), 0);
        QCOMPARE(scalar(db(), "SELECT total FROM folder WHERE id = ?", {m_archive}), 1);
        QCOMPARE(ops().size(), 1);
        QCOMPARE(ops().at(0).kind, OperationKind::Append);
        QCOMPARE(ops().at(0).folder, m_archive);
        for (int i = 0; i < 25; ++i) {
            QVERIFY(m_store->operationsFailed(m_account));
        }
        QCOMPARE(ops().size(), 1);

        // Uploaded: a copy a look at the folder brought already goes.
        const qint64 twin = add(m_archive, header(55, QStringLiteral("Re: Plan")));
        QVERIFY(m_store->localUploaded(row, 55, m_archive));
        QCOMPARE(uidOf(row), 55);
        QVERIFY(!exists(twin));
        QVERIFY(m_store->raw(row).isEmpty());
        QCOMPARE(scalar(db(), "SELECT COUNT(*) FROM message WHERE folder = ? AND uid = 55", {m_archive}), 1);
        // The message was thrown away while it was on its way: the copy on
        // the server goes again.
        const int before = ops().size();
        QVERIFY(m_store->localUploaded(4711, 56, m_archive));
        QCOMPARE(ops().size(), before + 1);
        QCOMPARE(ops().last().kind, OperationKind::Expunge);
        QCOMPARE(ops().last().folder, m_archive);
        QCOMPARE(ops().last().uid, 56);
        QVERIFY(m_store->finishOperations({ops().last()}));

        const qint64 draft = m_store->addLocal(m_archive, header(0, QStringLiteral("Draft")), QByteArray("x"), QString(), QString(), {});
        QVERIFY(m_store->queueAppend(draft));
        QVERIFY(m_store->removeLocal(draft));
        QVERIFY(!exists(draft));
        QCOMPARE(scalar(db(), "SELECT total FROM folder WHERE id = ?", {m_archive}), 1);
        QCOMPARE(scalar(db(), "SELECT COUNT(*) FROM raw"), 0);
    }

    void partFileStaysInItsFolder_data()
    {
        QTest::addColumn<QString>("name");
        QTest::addColumn<QString>("file");
        QTest::newRow("plain") << QStringLiteral("Rechnung März.pdf") << QStringLiteral("Rechnung März.pdf");
        QTest::newRow("slashes") << QStringLiteral("../../etc/passwd") << QStringLiteral("passwd");
        QTest::newRow("backslashes") << QStringLiteral("C:\\Users\\x\\y.doc") << QStringLiteral("y.doc");
        QTest::newRow("hidden") << QStringLiteral("..profile") << QStringLiteral("profile");
        QTest::newRow("dots only") << QStringLiteral("..") << QStringLiteral("part-1.2");
        QTest::newRow("empty") << QString() << QStringLiteral("part-1.2");
        QTest::newRow("long") << QString(300, QLatin1Char('a')) << QString(120, QLatin1Char('a'));
    }

    void partFileStaysInItsFolder()
    {
        QFETCH(QString, name);
        QFETCH(QString, file);
        const QString path = partFile(17, QStringLiteral("1.2"), name);
        QCOMPARE(path, partsPath() + QStringLiteral("/17/1.2/") + file);
        QVERIFY(partsPath().startsWith(m_dir.path()));
    }

    void partFileNameFitsTheFileSystem()
    {
        // 120 characters of a CJK name are 360 bytes in UTF-8; file names
        // may have 255 bytes.
        const QString path = partFile(1, QStringLiteral("2"), QString(100, QChar(0x6587)) + QStringLiteral(".pdf"));
        QVERIFY(QFileInfo(path).fileName().toUtf8().size() <= 255);
    }
};

QTEST_GUILESS_MAIN(StoreTest)
#include "storetest.moc"
