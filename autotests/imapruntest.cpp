// SPDX-FileCopyrightText: 2026 masterxq
// SPDX-License-Identifier: GPL-3.0-or-later

// ImapRun and the queue against a real Dovecot (mailserver.py). Every test
// starts a fresh server with the fixed set of messages and a new database.

#include "imaprun.h"
#include "mailserver.h"
#include "mime.h"
#include "schema.h"
#include "testutil.h"

#include <QDateTime>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QLoggingCategory>
#include <QPointer>
#include <QRegularExpression>
#include <QTest>
#include <QTimer>

#include <functional>
#include <memory>
#include <tuple>

using namespace Postling;
using namespace TestUtil;

namespace
{

const QByteArray Png = QByteArray::fromHex(
    "89504e470d0a1a0a0000000d4948445200000001000000010806000000"
    "1f15c4890000000d49444154789c6360f8cfc0f01f0005000201a5f64598"
    "0000000049454e44ae426082");

QByteArray now()
{
    return QDateTime::currentDateTimeUtc().toString(Qt::RFC2822Date).toLatin1();
}

QByteArray newReply()
{
    return "From: Fritz Example <fritz@example.org>\n"
           "To: anna@example.org\n"
           "Subject: Re: Lunch on Friday?\n"
           "Message-ID: <lunch-3@example.org>\n"
           "In-Reply-To: <lunch-2@example.org>\n"
           "References: <lunch-1@example.org> <lunch-2@example.org>\n"
           "Date: "
        + now()
        + "\n"
          "MIME-Version: 1.0\n"
          "Content-Type: text/plain; charset=utf-8\n"
          "\n"
          "Count me in as well.\n";
}

QByteArray latin1Message()
{
    return "From: =?ISO-8859-1?Q?J=FCrgen?= <juergen@example.de>\n"
           "To: anna@example.org\n"
           "Subject: =?ISO-8859-1?Q?=DCberweisung_f=FCr_M=E4rz?=\n"
           "Message-ID: <latin1@example.de>\n"
           "Date: "
        + now()
        + "\n"
          "MIME-Version: 1.0\n"
          "Content-Type: text/plain; charset=ISO-8859-1\n"
          "Content-Transfer-Encoding: quoted-printable\n"
          "\n"
          "Sch=F6ne Gr=FC=DFe aus K=F6ln, und eine sehr lange Zeile, die weich umbrochen wer=\n"
          "den muss.\n";
}

// A text attachment in quoted-printable with a soft line break, unread.
QByteArray notesMessage()
{
    return "From: Bea Example <bea@example.org>\n"
           "To: anna@example.org\n"
           "Subject: Notes attached\n"
           "Message-ID: <notes@example.org>\n"
           "Date: "
        + now()
        + "\n"
          "MIME-Version: 1.0\n"
          "Content-Type: multipart/mixed; boundary=\"b1\"\n"
          "\n"
          "--b1\n"
          "Content-Type: text/plain; charset=utf-8\n"
          "\n"
          "See the notes.\n"
          "--b1\n"
          "Content-Type: text/plain; charset=utf-8; name=\"Notizen.txt\"\n"
          "Content-Disposition: attachment; filename*=utf-8''Notizen%20f%C3%BCr%20J%C3%B6rg.txt\n"
          "Content-Transfer-Encoding: quoted-printable\n"
          "\n"
          "Erste Zeile mit =C3=9Cmlauten.\n"
          "Eine sehr lange Zeile ohne Umbruch im Original, die quoted-printable weich um=\n"
          "gebrochen werden musste, damit sie in 76 Zeichen passt.\n"
          "--b1--\n";
}

// A forwarded message with an attachment of its own: nested BODYSTRUCTURE.
QByteArray forwardedMessage()
{
    return "From: Carl Example <carl@example.org>\n"
           "To: anna@example.org\n"
           "Subject: Fwd: Offer\n"
           "Message-ID: <fwd@example.org>\n"
           "Date: "
        + now()
        + "\n"
          "MIME-Version: 1.0\n"
          "Content-Type: multipart/mixed; boundary=\"outer\"\n"
          "\n"
          "--outer\n"
          "Content-Type: text/plain; charset=utf-8\n"
          "\n"
          "See below.\n"
          "--outer\n"
          "Content-Type: message/rfc822\n"
          "Content-Disposition: attachment; filename=\"offer.eml\"\n"
          "\n"
          "From: Shop <shop@example.com>\n"
          "Subject: Offer\n"
          "MIME-Version: 1.0\n"
          "Content-Type: multipart/mixed; boundary=\"inner\"\n"
          "\n"
          "--inner\n"
          "Content-Type: text/plain\n"
          "\n"
          "The inner text.\n"
          "--inner\n"
          "Content-Type: application/pdf\n"
          "Content-Disposition: attachment; filename*=utf-8''Angebot%20f%C3%BCr%20Anna.pdf\n"
          "Content-Transfer-Encoding: base64\n"
          "\n"
          "JVBERi0xLjQK\n"
          "--inner--\n"
          "--outer--\n";
}

}

class ImapRunTest : public QObject
{
    Q_OBJECT

private:
    struct Result {
        bool finished = false;
        bool deleted = false;
        AccountState state = AccountState::Failed;
        QString error;
        bool complete = false;
        bool foldersChanged = false;
        QSet<qint64> changed;
        QList<std::pair<qint64, bool>> bodies;
        QList<std::tuple<qint64, QString, QString>> parts;
        QList<std::pair<qint64, QString>> sent;
    };

    MailServer m_server;
    SmtpSink m_smtpSink;
    // Given to every run as the server for sending, if set.
    std::function<void(ImapRun::SmtpAnswer)> m_smtp;
    std::unique_ptr<QTemporaryDir> m_dir;
    std::unique_ptr<Store> m_store;
    qint64 m_account = 0;

    Database &db()
    {
        return m_store->database();
    }

    Server server(int port = 0, const QString &password = QLatin1String(MailServer::Password)) const
    {
        Server s;
        s.host = QStringLiteral("127.0.0.1");
        s.port = port ? port : m_server.port();
        s.socketType = QStringLiteral("Plain");
        s.authenticationType = QStringLiteral("PasswordCleartext");
        s.userName = QLatin1String(MailServer::User);
        s.password = password;
        return s;
    }

    // A port nobody listens on.
    Server deadServer() const
    {
        return server(MailServer::freePort(m_server.port() + 1000));
    }

    static SyncPolicy policy()
    {
        SyncPolicy p;
        p.bodySince = QDateTime::currentSecsSinceEpoch() - 90 * 86400;
        return p;
    }

    static SyncPolicy tasks()
    {
        SyncPolicy p = policy();
        p.tasksOnly = true;
        return p;
    }

    Result run(const SyncPolicy &policy, const Server &server, const std::function<void(ImapRun *)> &afterStart = {})
    {
        Result r;
        auto *run = new ImapRun(*m_store, m_account, server, policy);
        if (m_smtp) {
            run->setSmtpProvider(m_smtp);
        }
        QPointer<ImapRun> guard(run);
        QEventLoop loop;
        {
            QObject context;
            connect(run, &ImapRun::finished, &context, [&](AccountState state, const QString &error, bool complete) {
                r.finished = true;
                r.state = state;
                r.error = error;
                r.complete = complete;
                loop.quit();
            });
            connect(run, &ImapRun::foldersChanged, &context, [&](qint64 account) {
                r.foldersChanged = r.foldersChanged || account == m_account;
            });
            connect(run, &ImapRun::folderChanged, &context, [&](qint64 folder) {
                r.changed.insert(folder);
            });
            connect(run, &ImapRun::bodyFetched, &context, [&](qint64 message, bool ok) {
                r.bodies.append({message, ok});
            });
            connect(run, &ImapRun::partFetched, &context, [&](qint64 message, const QString &part, const QString &file) {
                r.parts.append({message, part, file});
            });
            connect(run, &ImapRun::sent, &context, [&](qint64 message, const QString &error) {
                r.sent.append({message, error});
            });
            QTimer::singleShot(30000, &loop, &QEventLoop::quit);
            run->start();
            if (afterStart) {
                afterStart(run);
            }
            if (!r.finished) {
                loop.exec();
            }
            if (!r.finished && guard) {
                // KIMAP gives up after its timeout of 40 s.
                guard->stop();
                QTimer::singleShot(60000, &loop, &QEventLoop::quit);
                loop.exec();
            }
            if (!r.finished) {
                qFatal("ImapRun did not finish");
            }
        }
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        r.deleted = guard.isNull();
        return r;
    }

    // A run that must succeed and finish everything.
    bool sync(const SyncPolicy &p = policy(), Result *out = nullptr)
    {
        const Result r = run(p, server());
        if (out) {
            *out = r;
        }
        if (r.state != AccountState::Ok) {
            qWarning() << "run failed:" << int(r.state) << r.error;
            return false;
        }
        return true;
    }

    qint64 folder(const QString &path)
    {
        return folderId(*m_store, m_account, path);
    }

    qint64 byMessageId(const QString &id)
    {
        return scalar(db(), "SELECT id FROM message WHERE message_id = ?", {id});
    }

    qint64 bySubject(const QString &subject)
    {
        return scalar(db(), "SELECT id FROM message WHERE subject = ?", {subject});
    }

    qint64 uidOf(qint64 message)
    {
        return scalar(db(), "SELECT COALESCE(uid, -1) FROM message WHERE id = ?", {message});
    }

    qint64 flagsOf(qint64 message)
    {
        return scalar(db(), "SELECT flags FROM message WHERE id = ?", {message});
    }

    QString plainOf(qint64 message)
    {
        return text(db(), "SELECT plain FROM body WHERE message = ?", {message});
    }

    QList<qint64> localUids(const QString &path)
    {
        return m_store->uids(folder(path));
    }

    qint64 count(const QString &path)
    {
        return scalar(db(), "SELECT COUNT(*) FROM message WHERE folder = ?", {folder(path)});
    }

    QStringList serverFlags(const QString &mailbox, qint64 uid)
    {
        return m_server.messages(mailbox).value(uid, {QStringLiteral("<missing>")});
    }

    bool seenOnServer(const QString &mailbox, qint64 uid)
    {
        const QStringList flags = serverFlags(mailbox, uid);
        return flags.contains(QStringLiteral("\\Seen")) || flags.contains(QStringLiteral("<missing>"));
    }

    QStringList snapshot()
    {
        return rows(db(), "SELECT folder, id, uid, flags, thread, body_state, subject FROM message ORDER BY folder, uid", 7);
    }

    bool doveadmFlagsAll(bool add, const QString &flag, const QString &mailbox)
    {
        bool ok = false;
        m_server.doveadm({QStringLiteral("flags"), add ? QStringLiteral("add") : QStringLiteral("remove"), QStringLiteral("-u"), QLatin1String(MailServer::User), flag,
                          QStringLiteral("mailbox"), mailbox, QStringLiteral("all")},
                         {}, &ok);
        return ok;
    }

    static QByteArray readFile(const QString &path)
    {
        QFile f(path);
        return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray("<cannot read>");
    }

private Q_SLOTS:
    void initTestCase()
    {
        const QString why = MailServer::skipReason();
        if (!why.isEmpty()) {
            QSKIP(qPrintable(why));
        }
    }

    void init()
    {
        QString error;
        QVERIFY2(m_server.start({}, &error), qPrintable(error));
        m_dir = std::make_unique<QTemporaryDir>();
        QVERIFY(m_dir->isValid());
        qputenv("XDG_CACHE_HOME", m_dir->filePath(QStringLiteral("cache")).toUtf8());
        m_store = std::make_unique<Store>();
        QVERIFY2(m_store->open(m_dir->filePath(QStringLiteral("mail.db")), &error), qPrintable(error));
        m_account = m_store->addAccount(QStringLiteral("koa-test"), QLatin1String(MailServer::User));
        QVERIFY(m_account);
    }

    void cleanup()
    {
        if (QTest::currentTestFailed()) {
            qWarning().noquote() << "dovecot log:\n" << m_server.log().right(2000);
        }
        m_smtp = nullptr;
        m_smtpSink.stop();
        m_store.reset();
        m_dir.reset();
        m_server.stop();
    }

    void initialSync()
    {
        Result r;
        QVERIFY(sync(policy(), &r));
        QVERIFY(r.complete);
        QVERIFY(r.foldersChanged);
        QVERIFY(r.deleted);
        QCOMPARE(m_store->account(m_account).state, AccountState::Ok);
        QVERIFY(m_store->account(m_account).lastSync > 0);

        // Folders and their roles from SPECIAL-USE.
        QHash<QString, Store::Folder> f;
        for (const Store::Folder &folder : m_store->folders(m_account)) {
            f.insert(folder.path, folder);
        }
        QCOMPARE(QSet<QString>(f.keyBegin(), f.keyEnd()),
                 (QSet<QString>{QStringLiteral("INBOX"), QStringLiteral("Drafts"), QStringLiteral("Sent"), QStringLiteral("Junk"), QStringLiteral("Trash"),
                                QStringLiteral("Projects"), QStringLiteral("Projects.Alpha")}));
        QCOMPARE(f[QStringLiteral("INBOX")].role, FolderRole::Inbox);
        QVERIFY(f[QStringLiteral("INBOX")].notify);
        QCOMPARE(f[QStringLiteral("Drafts")].role, FolderRole::Drafts);
        QCOMPARE(f[QStringLiteral("Sent")].role, FolderRole::Sent);
        QCOMPARE(f[QStringLiteral("Junk")].role, FolderRole::Spam);
        QCOMPARE(f[QStringLiteral("Trash")].role, FolderRole::Trash);
        QVERIFY(!f[QStringLiteral("Junk")].sync);
        QVERIFY(!f[QStringLiteral("Trash")].sync);
        QCOMPARE(f[QStringLiteral("Projects.Alpha")].name, QStringLiteral("Alpha"));
        QCOMPARE(f[QStringLiteral("Projects.Alpha")].delimiter, QStringLiteral("."));
        QVERIFY(f[QStringLiteral("Projects.Alpha")].sync);
        QVERIFY(!f[QStringLiteral("Projects")].selectable);
        QVERIFY(f[QStringLiteral("INBOX")].uidValidity > 0);
        QCOMPARE(f[QStringLiteral("INBOX")].uidNext, 9);
        QCOMPARE(f[QStringLiteral("INBOX")].backfill, 1);

        // What the server has, nothing more.
        QCOMPARE(localUids(QStringLiteral("INBOX")), m_server.uids(QStringLiteral("INBOX")));
        QCOMPARE(localUids(QStringLiteral("Sent")), m_server.uids(QStringLiteral("Sent")));
        QCOMPARE(localUids(QStringLiteral("Drafts")), m_server.uids(QStringLiteral("Drafts")));
        QCOMPARE(localUids(QStringLiteral("Projects.Alpha")), m_server.uids(QStringLiteral("Projects.Alpha")));
        // Spam and trash wait until they are opened.
        QCOMPARE(count(QStringLiteral("Junk")), 0);
        QCOMPARE(count(QStringLiteral("Trash")), 0);
        QCOMPARE(scalar(db(), "SELECT total FROM folder WHERE path = 'INBOX'"), 8);
        QCOMPARE(scalar(db(), "SELECT unread FROM folder WHERE path = 'INBOX'"), 3);

        // Headers.
        const qint64 lunch1 = byMessageId(QStringLiteral("lunch-1@example.org"));
        const qint64 lunch2 = byMessageId(QStringLiteral("lunch-2@example.org"));
        QVERIFY(lunch1 && lunch2);
        QCOMPARE(rows(db(), "SELECT subject, sender_name, sender_address, recipients, cc, in_reply_to, refs FROM message WHERE id = ?", 7, {lunch2}),
                 QStringList{QStringLiteral("Re: Lunch on Friday?|Carl Example|carl@example.org|anna@example.org, bea@example.org|Dora Example <dora@example.org>|"
                                            "lunch-1@example.org|lunch-1@example.org")});
        const qint64 zurich = bySubject(QStringLiteral("Grüße aus Zürich – ganz herzlich"));
        QVERIFY(zurich);
        QCOMPARE(text(db(), "SELECT sender_name FROM message WHERE id = ?", {zurich}), QStringLiteral("Jörg Müller"));
        const qint64 digest = bySubject(QStringLiteral("Your weekly digest"));
        QCOMPARE(text(db(), "SELECT list_unsubscribe FROM message WHERE id = ?", {digest}),
                 QStringLiteral("<https://lists.example.com/unsub?u=1>, <mailto:unsub@lists.example.com>"));
        const qint64 age = QDateTime::currentSecsSinceEpoch() - scalar(db(), "SELECT date FROM message WHERE id = ?", {lunch1});
        QVERIFY2(age > 3000 && age < 4200, qPrintable(QString::number(age)));
        QVERIFY(scalar(db(), "SELECT size FROM message WHERE id = ?", {lunch1}) > 100);

        // Flags.
        QCOMPARE(flagsOf(lunch1), 0);
        QCOMPARE(flagsOf(lunch2), qint64(Seen));
        QCOMPARE(flagsOf(zurich), qint64(Flagged));
        QCOMPARE(flagsOf(byMessageId(QStringLiteral("manual-1@example.org"))), qint64(Seen | Answered));
        QCOMPARE(flagsOf(bySubject(QStringLiteral("Draft of the speech"))), qint64(Seen | Draft));

        // Conversations, also across folders.
        auto thread = [this](qint64 m) {
            return scalar(db(), "SELECT thread FROM message WHERE id = ?", {m});
        };
        QCOMPARE(thread(lunch1), thread(lunch2));
        QCOMPARE(thread(byMessageId(QStringLiteral("manual-1@example.org"))), thread(byMessageId(QStringLiteral("manual-2@example.org"))));
        QVERIFY(thread(zurich) != thread(lunch1));
        QCOMPARE(scalar(db(), "SELECT COUNT(DISTINCT thread) FROM message"), 9);

        // Parts and attachments.
        const qint64 invoice = bySubject(QStringLiteral("Invoice 2026-117"));
        const qint64 photos = bySubject(QStringLiteral("Photos"));
        QCOMPARE(scalar(db(), "SELECT attachments FROM message WHERE id = ?", {invoice}), 1);
        QCOMPARE(scalar(db(), "SELECT attachments FROM message WHERE id = ?", {photos}), 1);
        QCOMPARE(rows(db(), "SELECT part_id, type, kind, name, encoding FROM part WHERE message = ? ORDER BY part_id", 5, {invoice}),
                 (QStringList{QStringLiteral("1|text/plain|0||7bit"), QStringLiteral("2|application/pdf|3|Rechnung März.pdf|base64")}));
        QCOMPARE(rows(db(), "SELECT part_id, type, kind, name, content_id FROM part WHERE message = ? ORDER BY part_id", 5, {photos}),
                 (QStringList{QStringLiteral("1.1|text/plain|0||NULL"), QStringLiteral("1.2.1|text/html|1||NULL"),
                              QStringLiteral("1.2.2|image/png|2||img1@example.org"), QStringLiteral("2|image/png|3|beach.png|NULL")}));
        QVERIFY(scalar(db(), "SELECT size FROM part WHERE message = ? AND part_id = '2'", {invoice}) > 5000);
        QCOMPARE(text(db(), "SELECT charset FROM part WHERE message = ? AND part_id = '1'", {invoice}).toLower(), QStringLiteral("utf-8"));

        // Texts of the last 90 days.
        QCOMPARE(scalar(db(), "SELECT COUNT(*) FROM message WHERE body_state = 0"), 1);
        const qint64 contract = bySubject(QStringLiteral("Contract from last year"));
        QCOMPARE(scalar(db(), "SELECT body_state FROM message WHERE id = ?", {contract}), 0);
        QCOMPARE(plainOf(lunch1).trimmed(), QStringLiteral("Hi Anna,\n\nare you free on Friday at noon?\n\nBea"));
        QCOMPARE(text(db(), "SELECT preview FROM message WHERE id = ?", {lunch2}), QStringLiteral("I am in."));
        QCOMPARE(plainOf(zurich).trimmed(), QStringLiteral("Hallo Anna,\n\nviele Grüße aus Zürich!"));
        QVERIFY(text(db(), "SELECT html FROM body WHERE message = ?", {zurich}).contains(QLatin1String("Gr&uuml;&szlig;e")));
        // HTML only: the words are still there.
        QVERIFY(text(db(), "SELECT html FROM body WHERE message = ?", {digest}).contains(QLatin1String("<h1>Digest</h1>")));
        QCOMPARE(plainOf(digest).simplified(), QStringLiteral("Digest Three new articles & one video."));
        QCOMPARE(text(db(), "SELECT preview FROM message WHERE id = ?", {digest}), QStringLiteral("Digest Three new articles & one video."));
        QCOMPARE(plainOf(photos).trimmed(), QStringLiteral("See the photos."));
        QVERIFY(text(db(), "SELECT html FROM body WHERE message = ?", {photos}).contains(QLatin1String("cid:img1@example.org")));

        // Searchable.
        QCOMPARE(search(db(), QStringLiteral("zurich")), QList<qint64>{zurich});
        // The quote in the reply is in the index as well.
        QCOMPARE(search(db(), QStringLiteral("noon")), (QList<qint64>{qMin(lunch1, lunch2), qMax(lunch1, lunch2)}));
        QCOMPARE(search(db(), QStringLiteral("dora")), QList<qint64>{lunch2});

        // Fetching the texts did not mark anything as read on the server.
        QVERIFY(!seenOnServer(QStringLiteral("INBOX"), uidOf(lunch1)));
        QVERIFY(!seenOnServer(QStringLiteral("INBOX"), uidOf(digest)));
        // What was there before is not news.
        QVERIFY(m_store->takeUnnotified(m_account).isEmpty());
        QVERIFY(!m_store->hasOperations(m_account));
    }

    void secondRunWithoutChanges()
    {
        QVERIFY(sync());
        const QStringList before = snapshot();
        const QString folders = rows(db(), "SELECT id, path, uidvalidity, uidnext, highestmodseq, backfill, total, unread FROM folder ORDER BY id", 8).join(QLatin1Char('\n'));
        Result r;
        QVERIFY(sync(policy(), &r));
        QVERIFY(r.complete);
        QCOMPARE(snapshot(), before);
        QCOMPARE(rows(db(), "SELECT id, path, uidvalidity, uidnext, highestmodseq, backfill, total, unread FROM folder ORDER BY id", 8).join(QLatin1Char('\n')), folders);
        QVERIFY2(r.changed.isEmpty(), "nothing changed, no folder must be reported as changed");
        QVERIFY(m_store->takeUnnotified(m_account).isEmpty());
    }

    void newMessageBetweenRuns()
    {
        QVERIFY(sync());
        const qint64 lunch1 = byMessageId(QStringLiteral("lunch-1@example.org"));
        QVERIFY(m_server.save(QStringLiteral("INBOX"), newReply()));
        Result r;
        QVERIFY(sync(policy(), &r));
        QCOMPARE(localUids(QStringLiteral("INBOX")), m_server.uids(QStringLiteral("INBOX")));
        QCOMPARE(count(QStringLiteral("INBOX")), 9);
        const qint64 fresh = byMessageId(QStringLiteral("lunch-3@example.org"));
        QVERIFY(fresh);
        QCOMPARE(scalar(db(), "SELECT thread FROM message WHERE id = ?", {fresh}), scalar(db(), "SELECT thread FROM message WHERE id = ?", {lunch1}));
        QCOMPARE(plainOf(fresh).trimmed(), QStringLiteral("Count me in as well."));
        QCOMPARE(scalar(db(), "SELECT unread FROM folder WHERE path = 'INBOX'"), 4);
        QVERIFY(r.changed.contains(folder(QStringLiteral("INBOX"))));
        QVERIFY(!r.changed.contains(folder(QStringLiteral("Sent"))));
        QCOMPARE(m_store->folder(folder(QStringLiteral("INBOX"))).uidNext, 10);

        const QList<Store::Unnotified> news = m_store->takeUnnotified(m_account);
        QCOMPARE(news.size(), 1);
        QCOMPARE(news.at(0).message, fresh);
        QCOMPARE(news.at(0).senderName, QStringLiteral("Fritz Example"));
        QCOMPARE(news.at(0).subject, QStringLiteral("Re: Lunch on Friday?"));
        QCOMPARE(news.at(0).preview, QStringLiteral("Count me in as well."));
    }

    void otherCharsetAndEncoding()
    {
        QVERIFY(m_server.save(QStringLiteral("INBOX"), latin1Message()));
        QVERIFY(sync());
        const qint64 m = byMessageId(QStringLiteral("latin1@example.de"));
        QVERIFY(m);
        QCOMPARE(text(db(), "SELECT subject FROM message WHERE id = ?", {m}), QStringLiteral("Überweisung für März"));
        QCOMPARE(text(db(), "SELECT sender_name FROM message WHERE id = ?", {m}), QStringLiteral("Jürgen"));
        QCOMPARE(plainOf(m).simplified(), QStringLiteral("Schöne Grüße aus Köln, und eine sehr lange Zeile, die weich umbrochen werden muss."));
        QCOMPARE(search(db(), QStringLiteral("koln")), QList<qint64>{m});
    }

    void deletedAndFlaggedOnServer()
    {
        QVERIFY(sync());
        const qint64 lunch1 = byMessageId(QStringLiteral("lunch-1@example.org"));
        const qint64 zurich = bySubject(QStringLiteral("Grüße aus Zürich – ganz herzlich"));
        const qint64 digest = bySubject(QStringLiteral("Your weekly digest"));
        const qint64 minutes = bySubject(QStringLiteral("Minutes of the meeting"));
        QVERIFY(m_server.expunge(QStringLiteral("INBOX"), uidOf(digest)));
        QVERIFY(m_server.setFlag(true, QStringLiteral("\\Seen"), QStringLiteral("INBOX"), uidOf(lunch1)));
        QVERIFY(m_server.setFlag(false, QStringLiteral("\\Flagged"), QStringLiteral("INBOX"), uidOf(zurich)));
        QVERIFY(m_server.setFlag(true, QStringLiteral("\\Flagged"), QStringLiteral("Projects.Alpha"), uidOf(minutes)));

        Result r;
        QVERIFY(sync(policy(), &r));
        QCOMPARE(localUids(QStringLiteral("INBOX")), m_server.uids(QStringLiteral("INBOX")));
        QCOMPARE(scalar(db(), "SELECT COUNT(*) FROM message WHERE id = ?", {digest}), 0);
        QVERIFY(search(db(), QStringLiteral("digest")).isEmpty());
        QCOMPARE(flagsOf(lunch1), qint64(Seen));
        QCOMPARE(flagsOf(zurich), 0);
        QCOMPARE(flagsOf(minutes), qint64(Seen | Flagged));
        QCOMPARE(scalar(db(), "SELECT total FROM folder WHERE path = 'INBOX'"), 7);
        QCOMPARE(scalar(db(), "SELECT unread FROM folder WHERE path = 'INBOX'"), 1);
        QVERIFY(r.changed.contains(folder(QStringLiteral("INBOX"))));
        QVERIFY(r.changed.contains(folder(QStringLiteral("Projects.Alpha"))));
    }

    void uidValidityChange()
    {
        QVERIFY(sync());
        const QList<qint64> before = ids(db(), "SELECT id FROM message WHERE folder = ?", {folder(QStringLiteral("INBOX"))});
        const qint64 sentRow = byMessageId(QStringLiteral("manual-2@example.org"));
        QVERIFY(m_server.setUidValidity(QStringLiteral("INBOX"), 4242));
        Result r;
        QVERIFY(sync(policy(), &r));
        QCOMPARE(m_store->folder(folder(QStringLiteral("INBOX"))).uidValidity, 4242);
        QCOMPARE(localUids(QStringLiteral("INBOX")), m_server.uids(QStringLiteral("INBOX")));
        QCOMPARE(count(QStringLiteral("INBOX")), 8);
        // Every message of the folder was fetched again.
        const QList<qint64> after = ids(db(), "SELECT id FROM message WHERE folder = ?", {folder(QStringLiteral("INBOX"))});
        for (qint64 id : after) {
            QVERIFY(!before.contains(id));
        }
        QCOMPARE(scalar(db(), "SELECT COUNT(*) FROM message WHERE folder = ? AND body_state = 1", {folder(QStringLiteral("INBOX"))}), 7);
        // Other folders are left alone, conversations still connect.
        QCOMPARE(byMessageId(QStringLiteral("manual-2@example.org")), sentRow);
        QCOMPARE(scalar(db(), "SELECT thread FROM message WHERE id = ?", {sentRow}),
                 scalar(db(), "SELECT thread FROM message WHERE id = ?", {byMessageId(QStringLiteral("manual-1@example.org"))}));
        // The messages are not new because they were fetched again.
        QVERIFY(m_store->takeUnnotified(m_account).isEmpty());
    }

    void headerLimitAndBackfill()
    {
        QString error;
        QVERIFY2(m_server.start({QStringLiteral("--bulk"), QStringLiteral("12")}, &error), qPrintable(error));
        // Old messages nobody has read yet.
        QVERIFY(doveadmFlagsAll(false, QStringLiteral("\\Seen"), QStringLiteral("INBOX")));
        const QList<qint64> server = m_server.uids(QStringLiteral("INBOX"));
        QCOMPARE(server.size(), 20);
        SyncPolicy p = policy();
        p.headersPerFolder = 5;

        Result r;
        QVERIFY(sync(p, &r));
        QVERIFY(!r.complete);
        QCOMPARE(localUids(QStringLiteral("INBOX")), server.mid(15));
        QCOMPARE(m_store->folder(folder(QStringLiteral("INBOX"))).backfill, server.at(14) + 1);
        QCOMPARE(localUids(QStringLiteral("Sent")), m_server.uids(QStringLiteral("Sent")));
        QVERIFY(m_store->takeUnnotified(m_account).isEmpty());

        QVERIFY(sync(p, &r));
        QVERIFY(!r.complete);
        QCOMPARE(localUids(QStringLiteral("INBOX")), server.mid(10));
        QCOMPARE(m_store->folder(folder(QStringLiteral("INBOX"))).backfill, server.at(9) + 1);
        const QList<Store::Unnotified> news = m_store->takeUnnotified(m_account);
        QVERIFY2(news.isEmpty(), qPrintable(QStringLiteral("%1 old messages announced").arg(news.size())));

        QVERIFY(sync(p, &r));
        QVERIFY(sync(p, &r));
        QVERIFY(r.complete);
        QCOMPARE(localUids(QStringLiteral("INBOX")), server);
        QCOMPARE(m_store->folder(folder(QStringLiteral("INBOX"))).backfill, 1);
        QCOMPARE(scalar(db(), "SELECT COUNT(*) FROM message WHERE folder = ? AND body_state = 0", {folder(QStringLiteral("INBOX"))}), 1);
        QCOMPARE(scalar(db(), "SELECT total FROM folder WHERE path = 'INBOX'"), 20);

        // Nothing left: the next run is complete at once.
        QVERIFY(sync(p, &r));
        QVERIFY(r.complete);
        QCOMPARE(localUids(QStringLiteral("INBOX")), server);
    }

    void deadlineInThePast()
    {
        SyncPolicy p = policy();
        p.deadline = QDateTime::currentMSecsSinceEpoch() - 1000;
        Result r;
        QVERIFY(sync(p, &r));
        QVERIFY(!r.complete);
        QVERIFY(folder(QStringLiteral("INBOX")));
        QCOMPARE(scalar(db(), "SELECT COUNT(*) FROM message"), 0);
        QVERIFY(sync(policy(), &r));
        QVERIFY(r.complete);
        QCOMPARE(count(QStringLiteral("INBOX")), 8);
    }

    void stopRightAfterStart()
    {
        const Result r = run(policy(), server(), [](ImapRun *run) {
            run->stop();
        });
        QCOMPARE(r.state, AccountState::Ok);
        QVERIFY(!r.complete);
        QVERIFY(r.deleted);
        QCOMPARE(scalar(db(), "SELECT COUNT(*) FROM message"), 0);
    }

    void stopDuringRun()
    {
        // Stopped when the first folder is done: the others wait.
        QObject context;
        const Result r = run(policy(), server(), [&](ImapRun *run) {
            connect(run, &ImapRun::folderChanged, &context, [run] {
                run->stop();
            });
        });
        QCOMPARE(r.state, AccountState::Ok);
        QVERIFY(!r.complete);
        QCOMPARE(r.changed, QSet<qint64>{folder(QStringLiteral("INBOX"))});
        QCOMPARE(count(QStringLiteral("INBOX")), 8);
        QCOMPARE(count(QStringLiteral("Drafts")), 0);
        QCOMPARE(count(QStringLiteral("Sent")), 0);
        // The next run catches up.
        Result again;
        QVERIFY(sync(policy(), &again));
        QVERIFY(again.complete);
        QCOMPARE(localUids(QStringLiteral("Sent")), m_server.uids(QStringLiteral("Sent")));
    }

    void wrongPassword()
    {
        const Result r = run(policy(), server(0, QStringLiteral("wrong")));
        QCOMPARE(r.state, AccountState::LoginFailed);
        QVERIFY(!r.error.isEmpty());
        QVERIFY(r.deleted);
        QCOMPARE(m_store->account(m_account).state, AccountState::LoginFailed);
        QVERIFY(m_store->folders(m_account).isEmpty());
    }

    void serverUnreachable()
    {
        const Result r = run(policy(), deadServer());
        QCOMPARE(r.state, AccountState::Unreachable);
        QVERIFY(!r.error.isEmpty());
        QVERIFY(r.deleted);
        QCOMPARE(m_store->account(m_account).state, AccountState::Unreachable);
        // A later successful run clears the state.
        QVERIFY(sync());
        QCOMPARE(m_store->account(m_account).state, AccountState::Ok);
        QVERIFY(m_store->account(m_account).error.isEmpty());
    }

    // The queue

    void flagsReachTheServer()
    {
        QVERIFY(sync());
        const qint64 lunch1 = byMessageId(QStringLiteral("lunch-1@example.org"));
        const qint64 lunch2 = byMessageId(QStringLiteral("lunch-2@example.org"));
        const qint64 digest = bySubject(QStringLiteral("Your weekly digest"));
        const qint64 draft = bySubject(QStringLiteral("Draft of the speech"));
        QVERIFY(m_store->queueFlags({lunch1, digest}, Seen, 0, nullptr));
        QVERIFY(m_store->queueFlags({digest, draft}, Flagged, 0, nullptr));
        QVERIFY(m_store->queueFlags({lunch2}, 0, Seen, nullptr));

        QVERIFY(sync(tasks()));
        QCOMPARE(serverFlags(QStringLiteral("INBOX"), uidOf(lunch1)), QStringList{QStringLiteral("\\Seen")});
        QCOMPARE(serverFlags(QStringLiteral("INBOX"), uidOf(digest)), (QStringList{QStringLiteral("\\Flagged"), QStringLiteral("\\Seen")}));
        QCOMPARE(serverFlags(QStringLiteral("INBOX"), uidOf(lunch2)), QStringList());
        QCOMPARE(serverFlags(QStringLiteral("Drafts"), uidOf(draft)), (QStringList{QStringLiteral("\\Draft"), QStringLiteral("\\Flagged"), QStringLiteral("\\Seen")}));
        QVERIFY(!m_store->hasOperations(m_account));
        QCOMPARE(scalar(db(), "SELECT COUNT(*) FROM message WHERE pending != 0"), 0);

        // The next full look agrees.
        QVERIFY(sync());
        QCOMPARE(flagsOf(lunch1), qint64(Seen));
        QCOMPARE(flagsOf(lunch2), 0);
        QCOMPARE(flagsOf(digest), qint64(Seen | Flagged));
        QCOMPARE(flagsOf(draft), qint64(Seen | Draft | Flagged));
        QCOMPARE(scalar(db(), "SELECT unread FROM folder WHERE path = 'INBOX'"), 2);
    }

    void moveToAnotherFolder()
    {
        QVERIFY(sync());
        const qint64 lunch1 = byMessageId(QStringLiteral("lunch-1@example.org"));
        const qint64 lunch2 = byMessageId(QStringLiteral("lunch-2@example.org"));
        const qint64 alpha = folder(QStringLiteral("Projects.Alpha"));
        const qint64 oldUid1 = uidOf(lunch1);
        // Not in the order of the UIDs: the new UIDs must still go to the
        // right messages.
        QVERIFY(m_store->queueMove({lunch2, lunch1}, alpha, nullptr));

        QVERIFY(sync(tasks()));
        QVERIFY(!m_store->hasOperations(m_account));
        QCOMPARE(m_server.uids(QStringLiteral("Projects.Alpha")).size(), 3);
        QVERIFY(!m_server.uids(QStringLiteral("INBOX")).contains(oldUid1));
        QCOMPARE(scalar(db(), "SELECT folder FROM message WHERE id = ?", {lunch1}), alpha);
        QCOMPARE(uidOf(lunch1), m_server.uidOf(QStringLiteral("Projects.Alpha"), QStringLiteral("lunch-1@example.org")));
        QCOMPARE(uidOf(lunch2), m_server.uidOf(QStringLiteral("Projects.Alpha"), QStringLiteral("lunch-2@example.org")));
        QVERIFY(uidOf(lunch1) > 0);
        QCOMPARE(scalar(db(), "SELECT COUNT(*) FROM message WHERE pending != 0"), 0);

        // No twins after a full look.
        QVERIFY(sync());
        QCOMPARE(localUids(QStringLiteral("Projects.Alpha")), m_server.uids(QStringLiteral("Projects.Alpha")));
        QCOMPARE(count(QStringLiteral("Projects.Alpha")), 3);
        QCOMPARE(localUids(QStringLiteral("INBOX")), m_server.uids(QStringLiteral("INBOX")));
        QCOMPARE(count(QStringLiteral("INBOX")), 6);
        QCOMPARE(byMessageId(QStringLiteral("lunch-1@example.org")), lunch1);
        QCOMPARE(scalar(db(), "SELECT total FROM folder WHERE path = 'Projects.Alpha'"), 3);
    }

    void moveIntoTrashAndOnward()
    {
        QVERIFY(sync());
        const qint64 lunch1 = byMessageId(QStringLiteral("lunch-1@example.org"));
        const qint64 invoice = bySubject(QStringLiteral("Invoice 2026-117"));
        // Into a folder that is not synchronised: the UID still arrives.
        QVERIFY(m_store->queueMove({invoice}, folder(QStringLiteral("Trash")), nullptr));
        // Twice before the server heard of the first.
        QVERIFY(m_store->queueMove({lunch1}, folder(QStringLiteral("Projects.Alpha")), nullptr));
        QVERIFY(m_store->queueMove({lunch1}, folder(QStringLiteral("Trash")), nullptr));

        QVERIFY(sync(tasks()));
        QVERIFY(!m_store->hasOperations(m_account));
        QCOMPARE(m_server.uids(QStringLiteral("Trash")).size(), 3);
        QCOMPARE(m_server.uids(QStringLiteral("Projects.Alpha")).size(), 1);
        QCOMPARE(m_server.uids(QStringLiteral("INBOX")).size(), 6);
        QCOMPARE(uidOf(lunch1), m_server.uidOf(QStringLiteral("Trash"), QStringLiteral("lunch-1@example.org")));
        QVERIFY(uidOf(lunch1) > 0);
        QVERIFY(uidOf(invoice) > 0);
        QCOMPARE(scalar(db(), "SELECT folder FROM message WHERE id = ?", {invoice}), folder(QStringLiteral("Trash")));
    }

    void readThenMove()
    {
        // The usual way: open a message (it becomes read), then archive it.
        QVERIFY(sync());
        const qint64 lunch1 = byMessageId(QStringLiteral("lunch-1@example.org"));
        QVERIFY(m_store->queueFlags({lunch1}, Seen, 0, nullptr));
        QVERIFY(m_store->queueMove({lunch1}, folder(QStringLiteral("Projects.Alpha")), nullptr));
        QVERIFY(sync(tasks()));
        QVERIFY(!m_store->hasOperations(m_account));
        const qint64 uid = m_server.uidOf(QStringLiteral("Projects.Alpha"), QStringLiteral("lunch-1@example.org"));
        QVERIFY(uid > 0);
        QCOMPARE(uidOf(lunch1), uid);
        QVERIFY(seenOnServer(QStringLiteral("Projects.Alpha"), uid));
        // The next look at the folder shows what the server has.
        QVERIFY(sync());
        QCOMPARE(flagsOf(lunch1), qint64(Seen));
    }

    void flagBetweenTwoMoves()
    {
        QVERIFY(sync());
        const qint64 lunch1 = byMessageId(QStringLiteral("lunch-1@example.org"));
        QVERIFY(m_store->queueMove({lunch1}, folder(QStringLiteral("Projects.Alpha")), nullptr));
        QVERIFY(m_store->queueFlags({lunch1}, Flagged, 0, nullptr));
        QVERIFY(m_store->queueMove({lunch1}, folder(QStringLiteral("Trash")), nullptr));
        QVERIFY(sync(tasks()));
        QVERIFY(!m_store->hasOperations(m_account));
        const qint64 uid = m_server.uidOf(QStringLiteral("Trash"), QStringLiteral("lunch-1@example.org"));
        QVERIFY(uid > 0);
        QCOMPARE(uidOf(lunch1), uid);
        QVERIFY(serverFlags(QStringLiteral("Trash"), uid).contains(QStringLiteral("\\Flagged")));
    }

    void expungeForGood()
    {
        QVERIFY(sync());
        const qint64 digest = bySubject(QStringLiteral("Your weekly digest"));
        const qint64 uid = uidOf(digest);
        QVERIFY(m_store->queueExpunge({digest}, nullptr));
        QCOMPARE(count(QStringLiteral("INBOX")), 7);
        QVERIFY(sync(tasks()));
        QVERIFY(!m_store->hasOperations(m_account));
        QVERIFY(!m_server.uids(QStringLiteral("INBOX")).contains(uid));
        QCOMPARE(m_server.uids(QStringLiteral("INBOX")).size(), 7);
        QCOMPARE(m_server.uids(QStringLiteral("Trash")).size(), 1);
        QVERIFY(sync());
        QCOMPARE(count(QStringLiteral("INBOX")), 7);
        QCOMPARE(localUids(QStringLiteral("INBOX")), m_server.uids(QStringLiteral("INBOX")));
    }

    void expungeAfterMove()
    {
        QVERIFY(sync());
        const qint64 lunch1 = byMessageId(QStringLiteral("lunch-1@example.org"));
        QVERIFY(m_store->queueMove({lunch1}, folder(QStringLiteral("Projects.Alpha")), nullptr));
        QVERIFY(m_store->queueExpunge({lunch1}, nullptr));
        QVERIFY(sync(tasks()));
        QVERIFY(!m_store->hasOperations(m_account));
        QCOMPARE(m_server.uids(QStringLiteral("Projects.Alpha")).size(), 1);
        QCOMPARE(m_server.uids(QStringLiteral("INBOX")).size(), 7);
        QCOMPARE(m_server.uidOf(QStringLiteral("Projects.Alpha"), QStringLiteral("lunch-1@example.org")), 0);
    }

    void fetchTextOnDemand()
    {
        SyncPolicy noTexts = policy();
        noTexts.bodySince = 0;
        QVERIFY(sync(noTexts));
        QCOMPARE(scalar(db(), "SELECT COUNT(*) FROM message WHERE body_state != 0"), 0);
        const qint64 lunch1 = byMessageId(QStringLiteral("lunch-1@example.org"));
        const qint64 contract = bySubject(QStringLiteral("Contract from last year"));
        const qint64 digest = bySubject(QStringLiteral("Your weekly digest"));
        for (qint64 m : {lunch1, contract, digest}) {
            QVERIFY(m_store->queueFetch(OperationKind::FetchBody, m, QString()));
        }
        Result r;
        QVERIFY(sync(tasks(), &r));
        QCOMPARE(r.bodies.size(), 3);
        for (const auto &[message, ok] : std::as_const(r.bodies)) {
            QVERIFY(ok);
            QCOMPARE(scalar(db(), "SELECT body_state FROM message WHERE id = ?", {message}), qint64(BodyState::Loaded));
        }
        QVERIFY(!m_store->hasOperations(m_account));
        QCOMPARE(plainOf(contract).trimmed(), QStringLiteral("The contract we talked about."));
        QCOMPARE(plainOf(digest).simplified(), QStringLiteral("Digest Three new articles & one video."));
        QCOMPARE(text(db(), "SELECT preview FROM message WHERE id = ?", {lunch1}), QStringLiteral("Hi Anna, are you free on Friday at noon? Bea"));
        // The folder is selected for writing here: the text must still be
        // fetched with PEEK.
        QVERIFY(!seenOnServer(QStringLiteral("INBOX"), uidOf(lunch1)));
        QVERIFY(!seenOnServer(QStringLiteral("INBOX"), uidOf(digest)));
    }

    void fetchAttachments()
    {
        QVERIFY(m_server.save(QStringLiteral("INBOX"), notesMessage()));
        QVERIFY(sync());
        const qint64 invoice = bySubject(QStringLiteral("Invoice 2026-117"));
        const qint64 photos = bySubject(QStringLiteral("Photos"));
        const qint64 notes = byMessageId(QStringLiteral("notes@example.org"));
        QVERIFY(invoice && photos && notes);
        QCOMPARE(text(db(), "SELECT name FROM part WHERE message = ? AND part_id = '2'", {notes}), QStringLiteral("Notizen für Jörg.txt"));
        QVERIFY(m_store->queueFetch(OperationKind::FetchPart, invoice, QStringLiteral("2")));
        QVERIFY(m_store->queueFetch(OperationKind::FetchPart, photos, QStringLiteral("2")));
        QVERIFY(m_store->queueFetch(OperationKind::FetchPart, photos, QStringLiteral("1.2.2")));
        QVERIFY(m_store->queueFetch(OperationKind::FetchPart, notes, QStringLiteral("2")));
        Result r;
        QVERIFY(sync(tasks(), &r));
        QVERIFY(!m_store->hasOperations(m_account));
        QCOMPARE(r.parts.size(), 4);
        QHash<QString, QString> files;
        for (const auto &[message, part, file] : std::as_const(r.parts)) {
            files.insert(QStringLiteral("%1/%2").arg(message).arg(part), file);
            QVERIFY2(!file.isEmpty(), qPrintable(QStringLiteral("part %1 of %2 not fetched").arg(part).arg(message)));
            QCOMPARE(scalar(db(), "SELECT local FROM part WHERE message = ? AND part_id = ?", {message, part}), 1);
        }
        const QString pdf = files.value(QStringLiteral("%1/2").arg(invoice));
        QCOMPARE(QFileInfo(pdf).fileName(), QStringLiteral("Rechnung März.pdf"));
        QCOMPARE(pdf, partFile(invoice, QStringLiteral("2"), QStringLiteral("Rechnung März.pdf")));
        QCOMPARE(readFile(pdf), QByteArray("%PDF-1.4\n") + QByteArray(5000, 'x'));
        const QString beach = files.value(QStringLiteral("%1/2").arg(photos));
        QCOMPARE(QFileInfo(beach).fileName(), QStringLiteral("beach.png"));
        QCOMPARE(readFile(beach), Png);
        QCOMPARE(readFile(files.value(QStringLiteral("%1/1.2.2").arg(photos))), Png);
        const QString txt = files.value(QStringLiteral("%1/2").arg(notes));
        QCOMPARE(QFileInfo(txt).fileName(), QStringLiteral("Notizen für Jörg.txt"));
        QByteArray content = readFile(txt);
        content.replace("\r\n", "\n");
        QCOMPARE(QString::fromUtf8(content),
                 QStringLiteral("Erste Zeile mit Ümlauten.\nEine sehr lange Zeile ohne Umbruch im Original, die quoted-printable weich umgebrochen werden "
                                "musste, damit sie in 76 Zeichen passt."));
        // Unread stays unread.
        QVERIFY(!seenOnServer(QStringLiteral("INBOX"), uidOf(notes)));

        // A message removed for good takes its files along.
        QVERIFY(m_store->queueExpunge({invoice}, nullptr));
        QVERIFY(sync(tasks()));
        QCOMPARE(scalar(db(), "SELECT COUNT(*) FROM part WHERE message = ?", {invoice}), 0);
        QVERIFY(!QFile::exists(pdf));
    }

    void forwardedMessageIsOneAttachment()
    {
        QVERIFY(m_server.save(QStringLiteral("INBOX"), forwardedMessage()));
        QVERIFY(sync());
        const qint64 fwd = byMessageId(QStringLiteral("fwd@example.org"));
        QVERIFY(fwd);
        QCOMPARE(rows(db(), "SELECT part_id, type, kind, name FROM part WHERE message = ? ORDER BY part_id", 4, {fwd}),
                 (QStringList{QStringLiteral("1|text/plain|0|"), QStringLiteral("2|message/rfc822|3|offer.eml")}));
        QCOMPARE(scalar(db(), "SELECT attachments FROM message WHERE id = ?", {fwd}), 1);
        QCOMPARE(plainOf(fwd).trimmed(), QStringLiteral("See below."));
        QVERIFY(m_store->queueFetch(OperationKind::FetchPart, fwd, QStringLiteral("2")));
        Result r;
        QVERIFY(sync(tasks(), &r));
        QCOMPARE(r.parts.size(), 1);
        const QByteArray eml = readFile(std::get<2>(r.parts.first()));
        QVERIFY2(eml.contains("Subject: Offer") && eml.contains("JVBERi0xLjQK"), eml.constData());
    }

    void fetchWholeMessage()
    {
        QVERIFY(sync());
        const qint64 lunch1 = byMessageId(QStringLiteral("lunch-1@example.org"));
        QVERIFY(m_store->queueFetch(OperationKind::FetchPart, lunch1, QString()));
        Result r;
        QVERIFY(sync(tasks(), &r));
        QCOMPARE(r.parts.size(), 1);
        const auto &[message, part, file] = r.parts.first();
        QCOMPARE(message, lunch1);
        QVERIFY(part.isEmpty());
        QVERIFY2(!file.isEmpty(), "the message was not fetched");
        QCOMPARE(QFileInfo(file).fileName(), QStringLiteral("message.eml"));
        const QByteArray eml = readFile(file);
        QVERIFY(eml.contains("Message-ID: <lunch-1@example.org>"));
        QVERIFY(eml.contains("are you free on Friday at noon?"));
        QVERIFY(!seenOnServer(QStringLiteral("INBOX"), uidOf(lunch1)));
    }

    void expungeKeepsOtherDeletedMessages()
    {
        // Another client marked a message as deleted without expunging it.
        QVERIFY(sync());
        const qint64 lunch1 = byMessageId(QStringLiteral("lunch-1@example.org"));
        const qint64 digest = bySubject(QStringLiteral("Your weekly digest"));
        const qint64 digestUid = uidOf(digest);
        QVERIFY(m_server.setFlag(true, QStringLiteral("\\Deleted"), QStringLiteral("INBOX"), digestUid));
        QVERIFY(m_store->queueExpunge({lunch1}, nullptr));
        QVERIFY(sync(tasks()));
        QCOMPARE(m_server.uidOf(QStringLiteral("INBOX"), QStringLiteral("lunch-1@example.org")), 0);
        QVERIFY(m_server.uids(QStringLiteral("INBOX")).contains(digestUid));
    }

    void serverWithoutExtensions()
    {
        // No CONDSTORE (flags by a plain FETCH), no MOVE (COPY, STORE,
        // EXPUNGE), no UIDPLUS.
        QString error;
        QVERIFY2(m_server.start({QStringLiteral("--without"), QStringLiteral("CONDSTORE,QRESYNC,MOVE,UIDPLUS")}, &error), qPrintable(error));
        Result r;
        QVERIFY(sync(policy(), &r));
        QVERIFY(r.complete);
        QCOMPARE(m_store->folder(folder(QStringLiteral("INBOX"))).highestModSeq, 0);
        QCOMPARE(localUids(QStringLiteral("INBOX")), m_server.uids(QStringLiteral("INBOX")));
        QCOMPARE(scalar(db(), "SELECT unread FROM folder WHERE path = 'INBOX'"), 3);

        const qint64 lunch1 = byMessageId(QStringLiteral("lunch-1@example.org"));
        const qint64 lunch2 = byMessageId(QStringLiteral("lunch-2@example.org"));
        const qint64 zurich = bySubject(QStringLiteral("Grüße aus Zürich – ganz herzlich"));
        const qint64 digest = bySubject(QStringLiteral("Your weekly digest"));
        QVERIFY(m_server.setFlag(true, QStringLiteral("\\Seen"), QStringLiteral("INBOX"), uidOf(lunch1)));
        QVERIFY(m_server.expunge(QStringLiteral("INBOX"), uidOf(digest)));
        QVERIFY(m_server.save(QStringLiteral("INBOX"), newReply()));
        QVERIFY(sync(policy(), &r));
        QCOMPARE(localUids(QStringLiteral("INBOX")), m_server.uids(QStringLiteral("INBOX")));
        QCOMPARE(flagsOf(lunch1), qint64(Seen));
        QVERIFY(byMessageId(QStringLiteral("lunch-3@example.org")));

        QVERIFY(m_store->queueMove({lunch2}, folder(QStringLiteral("Projects.Alpha")), nullptr));
        QVERIFY(m_store->queueExpunge({zurich}, nullptr));
        QVERIFY(m_store->queueFlags({lunch1}, Flagged, 0, nullptr));
        QVERIFY(sync(tasks()));
        QVERIFY(!m_store->hasOperations(m_account));
        QCOMPARE(m_server.uids(QStringLiteral("Projects.Alpha")).size(), 2);
        QVERIFY(m_server.uidOf(QStringLiteral("Projects.Alpha"), QStringLiteral("lunch-2@example.org")) > 0);
        QCOMPARE(m_server.uidOf(QStringLiteral("INBOX"), QStringLiteral("lunch-2@example.org")), 0);
        QCOMPARE(m_server.uids(QStringLiteral("INBOX")).size(), 6);
        QCOMPARE(serverFlags(QStringLiteral("INBOX"), uidOf(lunch1)), (QStringList{QStringLiteral("\\Flagged"), QStringLiteral("\\Seen")}));

        QVERIFY(sync());
        QCOMPARE(localUids(QStringLiteral("Projects.Alpha")), m_server.uids(QStringLiteral("Projects.Alpha")));
        QCOMPARE(count(QStringLiteral("Projects.Alpha")), 2);
        QCOMPARE(scalar(db(), "SELECT COUNT(*) FROM message WHERE message_id = 'lunch-2@example.org'"), 1);
        QCOMPARE(localUids(QStringLiteral("INBOX")), m_server.uids(QStringLiteral("INBOX")));
        QCOMPARE(flagsOf(lunch1), qint64(Seen | Flagged));
    }

    void moveWithoutMoveKeepsOtherDeletedMessages()
    {
        QString error;
        QVERIFY2(m_server.start({QStringLiteral("--without"), QStringLiteral("MOVE")}, &error), qPrintable(error));
        QVERIFY(sync());
        const qint64 lunch1 = byMessageId(QStringLiteral("lunch-1@example.org"));
        const qint64 digestUid = uidOf(bySubject(QStringLiteral("Your weekly digest")));
        QVERIFY(m_server.setFlag(true, QStringLiteral("\\Deleted"), QStringLiteral("INBOX"), digestUid));
        QVERIFY(m_store->queueMove({lunch1}, folder(QStringLiteral("Projects.Alpha")), nullptr));
        QVERIFY(sync(tasks()));
        QCOMPARE(uidOf(lunch1), m_server.uidOf(QStringLiteral("Projects.Alpha"), QStringLiteral("lunch-1@example.org")));
        QVERIFY(uidOf(lunch1) > 0);
        QCOMPARE(m_server.uidOf(QStringLiteral("INBOX"), QStringLiteral("lunch-1@example.org")), 0);
        QVERIFY(m_server.uids(QStringLiteral("INBOX")).contains(digestUid));
    }

    void folderListChanges()
    {
        bool ok = false;
        m_server.doveadm({QStringLiteral("mailbox"), QStringLiteral("create"), QStringLiteral("-s"), QStringLiteral("-u"), QLatin1String(MailServer::User),
                          QStringLiteral("Gone")},
                         {}, &ok);
        QVERIFY(ok);
        QVERIFY(m_server.save(QStringLiteral("Gone"), newReply()));
        QVERIFY(sync());
        const qint64 gone = byMessageId(QStringLiteral("lunch-3@example.org"));
        QVERIFY(gone);
        QVERIFY(folder(QStringLiteral("Gone")));
        const QString odd = QStringLiteral("Prüfung & Co");
        m_server.doveadm({QStringLiteral("mailbox"), QStringLiteral("create"), QStringLiteral("-s"), QStringLiteral("-u"), QLatin1String(MailServer::User), odd}, {}, &ok);
        QVERIFY(ok);
        QVERIFY(m_server.save(odd, latin1Message()));
        m_server.doveadm({QStringLiteral("mailbox"), QStringLiteral("delete"), QStringLiteral("-s"), QStringLiteral("-u"), QLatin1String(MailServer::User),
                          QStringLiteral("Gone")},
                         {}, &ok);
        QVERIFY(ok);

        Result r;
        QVERIFY(sync(policy(), &r));
        QVERIFY(r.foldersChanged);
        QCOMPARE(folder(QStringLiteral("Gone")), 0);
        QCOMPARE(scalar(db(), "SELECT COUNT(*) FROM message WHERE id = ?", {gone}), 0);
        // The conversation it belonged to is still there.
        QVERIFY(byMessageId(QStringLiteral("lunch-1@example.org")));
        const qint64 oddFolder = folder(odd);
        QVERIFY(oddFolder);
        QVERIFY(m_store->folder(oddFolder).subscribed);
        QCOMPARE(localUids(odd), m_server.uids(odd));
        QCOMPARE(count(odd), 1);

        // Writing into it needs the name encoded for IMAP as well.
        const qint64 lunch1 = byMessageId(QStringLiteral("lunch-1@example.org"));
        QVERIFY(m_store->queueMove({lunch1}, oddFolder, nullptr));
        QVERIFY(m_store->queueFlags({byMessageId(QStringLiteral("latin1@example.de"))}, Flagged, 0, nullptr));
        QVERIFY(sync(tasks()));
        QVERIFY(!m_store->hasOperations(m_account));
        QCOMPARE(uidOf(lunch1), m_server.uidOf(odd, QStringLiteral("lunch-1@example.org")));
        QVERIFY(uidOf(lunch1) > 0);
        QVERIFY(serverFlags(odd, uidOf(byMessageId(QStringLiteral("latin1@example.de")))).contains(QStringLiteral("\\Flagged")));
    }

    void operationQueuedDuringRun()
    {
        QVERIFY(sync());
        const qint64 lunch1 = byMessageId(QStringLiteral("lunch-1@example.org"));
        QObject context;
        bool queued = false;
        QVERIFY(m_server.save(QStringLiteral("INBOX"), newReply()));
        const Result r = run(policy(), server(), [&](ImapRun *run) {
            connect(run, &ImapRun::folderChanged, &context, [&] {
                if (!queued) {
                    queued = m_store->queueFlags({lunch1}, Flagged, 0, nullptr);
                }
            });
        });
        QCOMPARE(r.state, AccountState::Ok);
        QVERIFY(queued);
        QVERIFY(!m_store->hasOperations(m_account));
        QCOMPARE(serverFlags(QStringLiteral("INBOX"), uidOf(lunch1)), QStringList{QStringLiteral("\\Flagged")});
    }

    void serverGoesAwayDuringRun()
    {
        QVERIFY(sync());
        const qint64 lunch1 = byMessageId(QStringLiteral("lunch-1@example.org"));
        QVERIFY(m_store->queueFlags({lunch1}, Seen, 0, nullptr));
        QVERIFY(m_server.save(QStringLiteral("INBOX"), newReply()));
        QObject context;
        const Result r = run(policy(), server(), [&](ImapRun *run) {
            connect(run, &ImapRun::folderChanged, &context, [&] {
                // Drops the connection of the user, as a lost network would.
                m_server.doveadm({QStringLiteral("kick"), QLatin1String(MailServer::User)});
            });
        });
        QCOMPARE(r.state, AccountState::Unreachable);
        QVERIFY(!r.complete);
        QVERIFY(r.deleted);
        QCOMPARE(m_store->account(m_account).state, AccountState::Unreachable);
        // What was stored stays; the flag went out before.
        QCOMPARE(count(QStringLiteral("INBOX")), 9);
        QVERIFY(!m_store->hasOperations(m_account));
        QCOMPARE(scalar(db(), "SELECT total FROM folder WHERE path = 'INBOX'"), 9);
    }

    void manyMessages()
    {
        QString error;
        QVERIFY2(m_server.start({QStringLiteral("--bulk"), QStringLiteral("450")}, &error), qPrintable(error));
        const QList<qint64> server = m_server.uids(QStringLiteral("INBOX"));
        QCOMPARE(server.size(), 458);
        Result r;
        QVERIFY(sync(policy(), &r));
        QVERIFY(!r.complete);
        QCOMPARE(localUids(QStringLiteral("INBOX")), server);
        QCOMPARE(scalar(db(), "SELECT COUNT(*) FROM message WHERE folder = ? AND body_state = 1", {folder(QStringLiteral("INBOX"))}), 200);
        QVERIFY(sync(policy(), &r));
        QVERIFY(!r.complete);
        QCOMPARE(scalar(db(), "SELECT COUNT(*) FROM message WHERE folder = ? AND body_state = 1", {folder(QStringLiteral("INBOX"))}), 400);
        QVERIFY(sync(policy(), &r));
        QVERIFY(r.complete);
        QCOMPARE(scalar(db(), "SELECT COUNT(*) FROM message WHERE folder = ? AND body_state = 0", {folder(QStringLiteral("INBOX"))}), 1);
        QCOMPARE(localUids(QStringLiteral("INBOX")), server);
        QCOMPARE(scalar(db(), "SELECT total FROM folder WHERE path = 'INBOX'"), 458);
        QCOMPARE(search(db(), QStringLiteral("\"bulk message 449\"")).size(), 1);
    }

    // Messages written here

    qint64 writeLocal(qint64 folder, int flags, Header *header = nullptr)
    {
        Mime::Outgoing out;
        out.fromName = QStringLiteral("Anna Example");
        out.fromAddress = QLatin1String(MailServer::User);
        out.to = QStringLiteral("Bea Example <bea@example.org>");
        out.bcc = QStringLiteral("eve@example.org");
        out.subject = QStringLiteral("Draft about the papaya");
        out.text = QStringLiteral("The papaya is ripe.");
        out.inReplyTo = QStringLiteral("lunch-2@example.org");
        out.references = {QStringLiteral("lunch-1@example.org")};
        Header h;
        const QByteArray raw = Mime::build(out, &h);
        h.flags = flags;
        if (header) {
            *header = h;
        }
        return m_store->addLocal(folder, h, raw, out.text, Mime::preview(out.text), {});
    }

    void appendDraft()
    {
        QVERIFY(sync());
        Header h;
        const qint64 draft = writeLocal(folder(QStringLiteral("Drafts")), Seen | Draft, &h);
        QVERIFY(draft);
        QCOMPARE(scalar(db(), "SELECT thread FROM message WHERE id = ?", {draft}),
                 scalar(db(), "SELECT thread FROM message WHERE id = ?", {byMessageId(QStringLiteral("lunch-1@example.org"))}));
        QVERIFY(m_store->queueAppend(draft));
        Result r;
        QVERIFY(sync(tasks(), &r));
        QVERIFY(!m_store->hasOperations(m_account));
        const qint64 uid = m_server.uidOf(QStringLiteral("Drafts"), h.messageId);
        QVERIFY(uid > 0);
        QCOMPARE(uidOf(draft), uid);
        QCOMPARE(serverFlags(QStringLiteral("Drafts"), uid).filter(QRegularExpression(QStringLiteral("^\\\\"))),
                 (QStringList{QStringLiteral("\\Draft"), QStringLiteral("\\Seen")}));
        QVERIFY(m_store->raw(draft).isEmpty());
        QVERIFY(r.changed.contains(folder(QStringLiteral("Drafts"))));
        // A draft keeps its Bcc on the server.
        QVERIFY(m_server.doveadm({QStringLiteral("fetch"), QStringLiteral("-u"), QLatin1String(MailServer::User), QStringLiteral("hdr"), QStringLiteral("mailbox"),
                                  QStringLiteral("Drafts"), QStringLiteral("uid"), QString::number(uid)})
                    .contains(QLatin1String("eve@example.org")));

        QVERIFY(sync());
        QCOMPARE(localUids(QStringLiteral("Drafts")), m_server.uids(QStringLiteral("Drafts")));
        QCOMPARE(count(QStringLiteral("Drafts")), 2);
        QCOMPARE(scalar(db(), "SELECT COUNT(*) FROM message WHERE message_id = ?", {h.messageId}), 1);
        QCOMPARE(byMessageId(h.messageId), draft);
    }

    void appendSentCopy()
    {
        QVERIFY(sync());
        Header h;
        const qint64 outbox = m_store->outbox(m_account);
        const qint64 message = writeLocal(outbox, Seen, &h);
        // What ImapRun does once the message went out.
        QVERIFY(m_store->localSent(message, folder(QStringLiteral("Sent"))));
        QVERIFY(sync(tasks()));
        QVERIFY(!m_store->hasOperations(m_account));
        const qint64 uid = m_server.uidOf(QStringLiteral("Sent"), h.messageId);
        QVERIFY(uid > 0);
        QCOMPARE(uidOf(message), uid);
        QCOMPARE(serverFlags(QStringLiteral("Sent"), uid).filter(QRegularExpression(QStringLiteral("^\\\\"))), QStringList{QStringLiteral("\\Seen")});
        QCOMPARE(count(QStringLiteral("Sent")), 2);
        QVERIFY(sync());
        QCOMPARE(localUids(QStringLiteral("Sent")), m_server.uids(QStringLiteral("Sent")));
        QCOMPARE(scalar(db(), "SELECT COUNT(*) FROM message WHERE message_id = ?", {h.messageId}), 1);
    }

    void appendIntoFolderThatIsGone()
    {
        QVERIFY(sync());
        const qint64 alpha = folder(QStringLiteral("Projects.Alpha"));
        Header h;
        const qint64 draft = writeLocal(alpha, Seen, &h);
        QVERIFY(m_store->queueAppend(draft));
        // The folder disappears on the server; the store does not know yet.
        Statement rename(db(), "UPDATE folder SET path = 'Projects.Removed' WHERE id = ?");
        rename.bind(1, alpha);
        QVERIFY(rename.run());
        QVERIFY(sync(tasks()));
        // Refused: the message stays here as it is.
        QVERIFY(m_store->messageRef(draft).id);
        QCOMPARE(uidOf(draft), -1);
        QVERIFY(!m_store->raw(draft).isEmpty());
        QCOMPARE(m_server.uidOf(QStringLiteral("Projects.Alpha"), h.messageId), 0);
    }

    void sendWithoutServerForSending()
    {
        QVERIFY(sync());
        const qint64 outbox = m_store->outbox(m_account);
        const qint64 lunch2 = byMessageId(QStringLiteral("lunch-2@example.org"));
        const qint64 message = writeLocal(outbox, Seen);
        QVERIFY(m_store->queueSend(message, lunch2, QStringLiteral("reply")));
        // Something after it in the queue still goes out.
        QVERIFY(m_store->queueFlags({lunch2}, Flagged, 0, nullptr));
        Result r;
        QVERIFY(sync(tasks(), &r));
        QCOMPARE(r.sent.size(), 1);
        QCOMPARE(r.sent.first().first, message);
        QVERIFY(!r.sent.first().second.isEmpty());
        QCOMPARE(m_store->sendError(message), r.sent.first().second);
        const QList<Store::Operation> left = m_store->operations(m_account);
        QCOMPARE(left.size(), 1);
        QCOMPARE(left.first().kind, OperationKind::Send);
        QCOMPARE(left.first().tries, 1);
        QCOMPARE(scalar(db(), "SELECT folder FROM message WHERE id = ?", {message}), outbox);
        QVERIFY(serverFlags(QStringLiteral("INBOX"), uidOf(lunch2)).contains(QStringLiteral("\\Flagged")));
        // Not answered: nothing was sent.
        QVERIFY(!serverFlags(QStringLiteral("INBOX"), uidOf(lunch2)).contains(QStringLiteral("\\Answered")));
        QCOMPARE(m_server.uids(QStringLiteral("Sent")).size(), 1);

        // Tried again by the next run.
        QVERIFY(sync(tasks(), &r));
        QCOMPARE(r.sent.size(), 1);
        QCOMPARE(m_store->operations(m_account).first().tries, 2);
    }

    // The sink as the server for sending, with this password.
    void useSmtpSink(const QString &password = QLatin1String(MailServer::Password), int port = 0)
    {
        Server s = server(port ? port : m_smtpSink.port(), password);
        m_smtp = [s](const ImapRun::SmtpAnswer &answer) {
            answer(true, s, QString());
        };
    }

    void sendReply()
    {
        QVERIFY(m_smtpSink.start());
        useSmtpSink();
        QVERIFY(sync());
        const qint64 outbox = m_store->outbox(m_account);
        const qint64 lunch2 = byMessageId(QStringLiteral("lunch-2@example.org"));
        Header h;
        const qint64 message = writeLocal(outbox, Seen, &h);
        QVERIFY(m_store->queueSend(message, lunch2, QStringLiteral("reply")));
        Result r;
        QVERIFY(sync(tasks(), &r));
        QCOMPARE(r.sent.size(), 1);
        QCOMPARE(r.sent.first(), (std::pair<qint64, QString>{message, QString()}));
        QVERIFY(!m_store->hasOperations(m_account));

        // What went out: everybody in the envelope, nobody sees the Bcc.
        QCOMPARE(m_smtpSink.messages().size(), 1);
        const QByteArray data = m_smtpSink.messages().first();
        const QByteArray envelope = m_smtpSink.envelopes().first();
        QVERIFY2(envelope.contains("from <anna@example.org>"), envelope.constData());
        QVERIFY2(envelope.contains("to <bea@example.org>"), envelope.constData());
        QVERIFY2(envelope.contains("to <eve@example.org>"), envelope.constData());
        QVERIFY(!data.toLower().contains("bcc:"));
        QVERIFY(!data.contains("eve@example.org"));
        QVERIFY(data.contains(QByteArray(QByteArray("Message-ID: <") + h.messageId.toLatin1() + '>')));
        QVERIFY(data.contains("In-Reply-To: <lunch-2@example.org>"));

        // The copy in Sent, with its Bcc, read; the answered message marked.
        const qint64 uid = m_server.uidOf(QStringLiteral("Sent"), h.messageId);
        QVERIFY(uid > 0);
        QCOMPARE(uidOf(message), uid);
        QCOMPARE(scalar(db(), "SELECT folder FROM message WHERE id = ?", {message}), folder(QStringLiteral("Sent")));
        QVERIFY(seenOnServer(QStringLiteral("Sent"), uid));
        QCOMPARE(scalar(db(), "SELECT COUNT(*) FROM message WHERE folder = ?", {outbox}), 0);
        QVERIFY(serverFlags(QStringLiteral("INBOX"), uidOf(lunch2)).contains(QStringLiteral("\\Answered")));
        QCOMPARE(flagsOf(lunch2), qint64(Seen | Answered));

        QVERIFY(sync());
        QCOMPARE(localUids(QStringLiteral("Sent")), m_server.uids(QStringLiteral("Sent")));
        QCOMPARE(scalar(db(), "SELECT COUNT(*) FROM message WHERE message_id = ?", {h.messageId}), 1);
        QCOMPARE(scalar(db(), "SELECT thread FROM message WHERE id = ?", {message}), scalar(db(), "SELECT thread FROM message WHERE id = ?", {lunch2}));
    }

    void sendForward()
    {
        QVERIFY(m_smtpSink.start());
        useSmtpSink();
        QVERIFY(sync());
        const qint64 invoice = bySubject(QStringLiteral("Invoice 2026-117"));
        const qint64 message = writeLocal(m_store->outbox(m_account), Seen);
        QVERIFY(m_store->queueSend(message, invoice, QStringLiteral("forward")));
        QVERIFY(sync(tasks()));
        QCOMPARE(m_smtpSink.messages().size(), 1);
        QVERIFY(serverFlags(QStringLiteral("INBOX"), uidOf(invoice)).contains(QStringLiteral("$Forwarded")));
        QVERIFY(!serverFlags(QStringLiteral("INBOX"), uidOf(invoice)).contains(QStringLiteral("\\Answered")));
    }

    void sendFails_data()
    {
        QTest::addColumn<QString>("how");
        QTest::newRow("refused") << QStringLiteral("refused");
        QTest::newRow("wrong password") << QStringLiteral("password");
        QTest::newRow("unreachable") << QStringLiteral("unreachable");
    }

    void sendFails()
    {
        QFETCH(QString, how);
        QVERIFY(m_smtpSink.start(how == QLatin1String("refused") ? QStringList{QStringLiteral("--refuse"), QStringLiteral("5.7.1 not today")} : QStringList()));
        if (how == QLatin1String("password")) {
            useSmtpSink(QStringLiteral("wrong"));
        } else if (how == QLatin1String("unreachable")) {
            useSmtpSink(QLatin1String(MailServer::Password), MailServer::freePort(m_smtpSink.port() + 500));
        } else {
            useSmtpSink();
        }
        QVERIFY(sync());
        const qint64 outbox = m_store->outbox(m_account);
        const qint64 lunch2 = byMessageId(QStringLiteral("lunch-2@example.org"));
        const qint64 message = writeLocal(outbox, Seen);
        QVERIFY(m_store->queueSend(message, lunch2, QStringLiteral("reply")));
        Result r;
        QVERIFY(sync(tasks(), &r));
        QCOMPARE(r.sent.size(), 1);
        QCOMPARE(r.sent.first().first, message);
        QVERIFY(!r.sent.first().second.isEmpty());
        if (how == QLatin1String("refused")) {
            QVERIFY2(r.sent.first().second.contains(QLatin1String("not today")), qPrintable(r.sent.first().second));
        }
        QCOMPARE(m_store->sendError(message), r.sent.first().second);
        QVERIFY(m_smtpSink.messages().isEmpty());
        QCOMPARE(m_store->operations(m_account).size(), 1);
        QCOMPARE(scalar(db(), "SELECT folder FROM message WHERE id = ?", {message}), outbox);
        QVERIFY(!m_store->raw(message).isEmpty());
        QCOMPARE(m_server.uids(QStringLiteral("Sent")).size(), 1);
        QVERIFY(!serverFlags(QStringLiteral("INBOX"), uidOf(lunch2)).contains(QStringLiteral("\\Answered")));
    }

    void operationsOnMessagesGoneFromServer()
    {
        SyncPolicy noTexts = policy();
        noTexts.bodySince = 0;
        QVERIFY(sync(noTexts));
        const qint64 lunch1 = byMessageId(QStringLiteral("lunch-1@example.org"));
        const qint64 lunch2 = byMessageId(QStringLiteral("lunch-2@example.org"));
        const qint64 zurich = bySubject(QStringLiteral("Grüße aus Zürich – ganz herzlich"));
        const qint64 invoice = bySubject(QStringLiteral("Invoice 2026-117"));
        const qint64 digest = bySubject(QStringLiteral("Your weekly digest"));
        for (qint64 m : {lunch1, lunch2, zurich, invoice, digest}) {
            QVERIFY(m_server.expunge(QStringLiteral("INBOX"), uidOf(m)));
        }
        QVERIFY(m_store->queueFlags({lunch1}, Flagged, 0, nullptr));
        QVERIFY(m_store->queueMove({lunch2}, folder(QStringLiteral("Projects.Alpha")), nullptr));
        QVERIFY(m_store->queueFetch(OperationKind::FetchBody, zurich, QString()));
        QVERIFY(m_store->queueFetch(OperationKind::FetchPart, invoice, QStringLiteral("2")));
        QVERIFY(m_store->queueExpunge({digest}, nullptr));

        Result r;
        QVERIFY(sync(tasks(), &r));
        QVERIFY(!m_store->hasOperations(m_account));
        QCOMPARE(r.parts.size(), 1);
        QCOMPARE(std::get<0>(r.parts.first()), invoice);
        QVERIFY(std::get<2>(r.parts.first()).isEmpty());
        QCOMPARE(r.bodies.size(), 1);
        QCOMPARE(r.bodies.first().first, zurich);
        QCOMPARE(scalar(db(), "SELECT body_state FROM message WHERE id = ?", {zurich}), 0);
        QVERIFY(!r.bodies.first().second);
        QCOMPARE(m_server.uids(QStringLiteral("Projects.Alpha")).size(), 1);
        QCOMPARE(scalar(db(), "SELECT COUNT(*) FROM message WHERE uid IS NULL"), 0);

        QVERIFY(sync());
        QCOMPARE(localUids(QStringLiteral("INBOX")), m_server.uids(QStringLiteral("INBOX")));
        QCOMPARE(count(QStringLiteral("INBOX")), 3);
        QCOMPARE(localUids(QStringLiteral("Projects.Alpha")), m_server.uids(QStringLiteral("Projects.Alpha")));
    }

    void operationsWaitWhileUnreachable()
    {
        QVERIFY(sync());
        const qint64 lunch1 = byMessageId(QStringLiteral("lunch-1@example.org"));
        const qint64 lunch2 = byMessageId(QStringLiteral("lunch-2@example.org"));
        QVERIFY(m_store->queueFlags({lunch1}, Flagged, 0, nullptr));
        QVERIFY(m_store->queueMove({lunch2}, folder(QStringLiteral("Projects.Alpha")), nullptr));

        const Result offline = run(tasks(), deadServer());
        QCOMPARE(offline.state, AccountState::Unreachable);
        QCOMPARE(m_store->operations(m_account).size(), 2);
        QCOMPARE(flagsOf(lunch1), qint64(Flagged));
        QCOMPARE(scalar(db(), "SELECT folder FROM message WHERE id = ?", {lunch2}), folder(QStringLiteral("Projects.Alpha")));
        QCOMPARE(uidOf(lunch2), -1);

        QVERIFY(sync(tasks()));
        QVERIFY(!m_store->hasOperations(m_account));
        QCOMPARE(serverFlags(QStringLiteral("INBOX"), uidOf(lunch1)), QStringList{QStringLiteral("\\Flagged")});
        QCOMPARE(uidOf(lunch2), m_server.uidOf(QStringLiteral("Projects.Alpha"), QStringLiteral("lunch-2@example.org")));
        QVERIFY(uidOf(lunch2) > 0);
    }

    void operationsSurviveManyUnreachableRuns()
    {
        // Every action of the user while there is no network starts a run
        // (Engine::kick); each fails with Unreachable.
        QVERIFY(sync());
        const qint64 lunch1 = byMessageId(QStringLiteral("lunch-1@example.org"));
        QVERIFY(m_store->queueFlags({lunch1}, Flagged, 0, nullptr));
        const Server dead = deadServer();
        QLoggingCategory::setFilterRules(QStringLiteral("postling.sync.warning=false\norg.kde.pim.kimap.warning=false"));
        for (int i = 0; i < 20; ++i) {
            QCOMPARE(run(tasks(), dead).state, AccountState::Unreachable);
        }
        QLoggingCategory::setFilterRules(QString());
        QCOMPARE(m_store->operations(m_account).size(), 1);
    }
};

QTEST_GUILESS_MAIN(ImapRunTest)
#include "imapruntest.moc"
