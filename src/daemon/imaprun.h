// SPDX-FileCopyrightText: 2026 masterxq
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "store.h"

#include <QElapsedTimer>
#include <QObject>
#include <QPointer>
#include <QSet>
#include <QTimer>

#include <functional>

class KJob;
namespace KIMAP
{
class Session;
struct Message;
}

namespace Postling
{

// How to reach a mail server, as KOnlineAccounts gives it.
struct Server {
    QString host;
    int port = 0;
    QString socketType; // SSL, STARTTLS, Plain
    QString authenticationType; // PasswordCleartext, OAuth2
    QString userName;
    QString password; // or the OAuth token
};

// How much one run fetches.
struct SyncPolicy {
    // Texts of messages dated after this (seconds since the epoch) are kept
    // on the device; 0: none.
    qint64 bodySince = 0;
    // ... unless the text parts of a message are larger than this.
    qint64 maxTextBytes = 256 * 1024;
    // Headers of at most this many messages are fetched per folder; what is
    // left over waits for the next run.
    int headersPerFolder = 2000;
    // Texts of at most this many messages are fetched per folder.
    int bodiesPerFolder = 200;
    // Only the folders that notify (large windows fetch everything).
    bool inboxOnly = false;
    // Only what is queued (table operation) and the folders it touches.
    bool tasksOnly = false;
    // With tasksOnly: also this folder, even if it is not synchronised in
    // the background (the user opened it).
    qint64 folder = 0;
    // Stop starting new work after this time (milliseconds since the epoch);
    // 0: no limit.
    qint64 deadline = 0;
    // A run while the display is off: a server has this long (milliseconds)
    // for each of its answers; 0: as long as KIMAP waits for any answer.
    int answerMs = 0;
};

/*
 * One synchronisation of one account: logs in, brings the folder list, the
 * headers and flags of the folders and the wanted texts up to date, logs
 * out. Deletes itself after finished().
 */
class ImapRun : public QObject
{
    Q_OBJECT

public:
    ImapRun(Store &store, qint64 account, const Server &server, const SyncPolicy &policy, QObject *parent = nullptr);
    ~ImapRun() override;

    // Asks for the server messages are sent through; answers with ok, the
    // server and, if not ok, the reason.
    using SmtpAnswer = std::function<void(bool, const Server &, const QString &)>;
    void setSmtpProvider(std::function<void(SmtpAnswer)> provider)
    {
        m_smtp = std::move(provider);
    }

    void start();
    // Ends the run after the current step.
    void stop();
    // Ends the run now, whatever the server does. Only a message that is
    // being sent, uploaded, copied or removed is waited for: cut off, it might
    // go out or lie on the server twice. connectionDead: the system slept in
    // between, the answer will hardly come any more.
    void abort(bool connectionDead = false);
    // See SyncPolicy::answerMs.
    bool dark() const
    {
        return m_policy.answerMs > 0;
    }
    // The time was up before the run could look at every folder.
    bool wasCut() const
    {
        return m_cut;
    }
    qint64 account() const
    {
        return m_account;
    }

Q_SIGNALS:
    // complete: nothing was left for a later run.
    void finished(Postling::AccountState state, const QString &error, bool complete);
    // The folder list of the account changed.
    void foldersChanged(qint64 account);
    // Messages of the folder were added, removed or changed.
    void folderChanged(qint64 folder);
    // Answers to the fetches the user asked for. file is empty when the
    // part could not be fetched.
    void bodyFetched(qint64 message, bool ok);
    void partFetched(qint64 message, const QString &partId, const QString &file);
    // A message of the outbox was sent, or could not be (error not empty).
    void sent(qint64 message, const QString &error);
    // The answer of the server to a search: rows of the messages found.
    void searchDone(qint64 folder, const QString &text, const QList<qint64> &rows);

private:
    using Next = std::function<void()>;

    using Done = std::function<void(bool)>;

    // From here on the server owes an answer to this job.
    void expect(KJob *job);
    // It came.
    void heard();
    // No answer came in time.
    void giveUp();
    void then(KJob *job, Next next);
    // Like then(), but a refusal of the server is not the end of the run.
    void attempt(KJob *job, Done done);
    void logout();

    void runOperations();
    void afterOperations();
    void selectForWork(qint64 folder, Done done);
    void batchDone();
    void storeFlags(const QList<qint64> &uids, int flags, bool set, Done done);
    void doFlags(const QList<qint64> &uids);
    void doMove(const QList<qint64> &uids);
    void doExpunge(const QList<qint64> &uids);
    void expungeOnly(const QList<qint64> &uids, Done done);
    void doFetchBody();
    void doFetchPart();
    void doSearch();
    void doAppend();
    void doSend();
    void sendDone(const QString &error);
    void fetchBodiesOf(const QList<Store::BodyRequest> &group, Done done);
    void fail(AccountState state, const QString &error);
    void finish();
    // Emits finished(), once.
    void over(AccountState state, const QString &error, bool complete);
    bool outOfTime() const;

    void login();
    void capabilities();
    void listFolders();
    void nextFolder();
    void selectFolder();
    void findChanges();
    void fetchUidList(Next next);
    void fetchHeaders();
    void fetchFlags();
    void fetchBodies();
    void fetchBodyGroup();
    void folderDone();

    Store &m_store;
    qint64 m_account;
    Server m_server;
    SyncPolicy m_policy;
    KIMAP::Session *m_session = nullptr;
    QStringList m_capabilities;
    bool m_done = false;
    bool m_stop = false;
    bool m_complete = true;
    bool m_cut = false;
    bool m_over = false;
    // The server is changing something that must not be cut in two, and the
    // one for sending is taking a message: see abort().
    bool m_changing = false;
    bool m_sending = false;
    // The connection was lost meanwhile.
    bool m_lost = false;
    QPointer<QTimer> m_sendPatience;
    // For answerMs, and for the answer to the logout.
    QTimer m_patience;
    // Since the server last answered something after the login.
    QElapsedTimer m_heard;

    // The queue: the operations at work, the folder selected for writing,
    // the folders that changed on the server.
    QList<Store::Operation> m_batch;
    qint64 m_writable = 0;
    QSet<qint64> m_touched;
    // Operations left alone for the rest of this run (a send that failed).
    QSet<qint64> m_skip;
    std::function<void(SmtpAnswer)> m_smtp;
    QObject *m_smtpSession = nullptr;
    bool m_ending = false;
    int m_passes = 0;

    QList<Store::Folder> m_folders;
    // The folder at work and what the server said about it.
    Store::Folder m_folder;
    qint64 m_uidValidity = 0;
    qint64 m_uidNext = 0;
    qint64 m_modSeq = 0;
    int m_exists = 0;
    bool m_firstSync = false;
    bool m_folderTouched = false;
    // UIDs whose headers are missing, highest first.
    QList<qint64> m_missing;
    int m_headersLeft = 0;
    // Messages whose text is being fetched, grouped by the same sections.
    QList<QList<Store::BodyRequest>> m_bodyGroups;
};

}
