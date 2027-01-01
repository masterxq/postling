// SPDX-FileCopyrightText: 2026 masterxq
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "accounts.h"
#include "backoff.h"
#include "imaprun.h"

#include <QDBusConnection>
#include <QHash>
#include <QObject>
#include <QSet>

#include <functional>

namespace Postling
{

/*
 * Decides what is synchronised when: one ImapRun per account at a time,
 * with a policy made from the settings (postlingrc), the reason for the run
 * and the kind of network.
 */
class Engine : public QObject
{
    Q_OBJECT

public:
    enum class Why {
        // A run in the background: only as long as the deadline allows.
        Background,
        // The user looks at the application: everything that is wanted.
        User,
        // Something the user did waits in the queue: only that.
        Tasks,
    };

    Engine(Store &store, Accounts &accounts, const QDBusConnection &systemBus, QObject *parent = nullptr);

    // deadline: milliseconds since the epoch, 0 for none.
    void syncAll(Why why, qint64 deadline = 0);
    // A look in the background while the display is off, where every second
    // the system is awake counts: a server that does not answer is given up
    // soon, and an account whose login is refused is tried less often. Runs
    // still going on are given up for it: only when the system slept since
    // they began. Always answered by idle().
    void syncDark(qint64 deadline);
    // There was no look at the accounts although it was time for one: for
    // reached().
    void missed();
    void syncAccount(qint64 account, Why why, qint64 deadline = 0, qint64 folder = 0);
    // The user opened the folder: brings it up to date, also when it is
    // not synchronised in the background (trash, spam).
    void syncFolder(qint64 folder);
    // What the user does with messages (rows of table message): shown at
    // once, sent to the server as soon as it can be reached.
    void setFlags(const QList<qint64> &messages, int set, int clear);
    void move(const QList<qint64> &messages, qint64 folder);
    // To the folder of their account with this role. Returns false when an
    // account has no such folder; nothing is moved then.
    bool moveToRole(const QList<qint64> &messages, FolderRole role);
    // To the trash; what is in the trash already, or has none, for good.
    void remove(const QList<qint64> &messages);
    // A message written here. Keys of `draft`: account (row), fromName,
    // to, cc, bcc, replyTo, subject, text, attachments (file paths),
    // original (row of the message answered or forwarded), how ("reply",
    // "forward"), replaces (row of the draft this one takes the place of).
    // Returns the row of the stored message, 0 on failure.
    qint64 saveDraft(const QVariantMap &draft);
    qint64 send(const QVariantMap &draft);
    // Asks the server for the messages of a folder that hold the words;
    // folder 0: every folder fetched in the background. Answered by
    // searchDone, once per folder.
    void searchServer(qint64 folder, const QString &text);
    void fetchBody(qint64 message);
    void fetchPart(qint64 message, const QString &partId);

    // The server said that something changed in the inbox of the account:
    // a look as in the background, after the run that is going on if any.
    void hint(qint64 account);
    // Somebody else got through to the server of the account: catches up if
    // the runs could not.
    void reached(qint64 account);

    // Lets the runs end after their current step.
    void stopAll();
    // Ends the runs of syncDark() now, or all if their connections are dead
    // (but see ImapRun::abort()).
    void abort(bool connectionsDead = false);
    // The system slept since the runs that are going on began.
    bool interrupted() const;
    // For tests: how long the system slept so far, in milliseconds.
    void setSleptClock(std::function<qint64()> slept)
    {
        m_slept = std::move(slept);
    }
    bool busy() const
    {
        return !m_runs.isEmpty() || m_pending > 0;
    }
    bool isSyncing(qint64 account) const
    {
        return m_runs.contains(account);
    }
    // The connection in use is paid by volume (NetworkManager).
    bool metered() const
    {
        return m_metered;
    }

Q_SIGNALS:
    void syncingChanged(qint64 account, bool syncing);
    void accountStateChanged(qint64 account);
    void foldersChanged(qint64 account);
    void folderChanged(qint64 folder);
    void bodyFetched(qint64 message, bool ok);
    void partFetched(qint64 message, const QString &partId, const QString &file);
    void sent(qint64 message, const QString &error);
    void searchDone(qint64 folder, const QString &text, const QList<qint64> &rows);
    // No run is left. complete: no account has more to fetch.
    void idle(bool complete);
    // The system uses another connection than before.
    void networkChanged();

private Q_SLOTS:
    void onNetworkProperties(const QString &interface, const QVariantMap &changed, const QStringList &invalidated);

private:
    // Starts the runs of all accounts that `wanted` is true for.
    void startAll(Why why, qint64 deadline, bool dark, const std::function<bool(qint64)> &wanted);
    void start(qint64 account, Why why, qint64 deadline, qint64 folder, bool dark);
    SyncPolicy policy(Why why, qint64 deadline) const;
    void checkIdle();
    // Keeps texts and attachments within the space the settings give them.
    void trimStorage();
    QSet<qint64> accountsOf(const QList<qint64> &messages);
    void queued(const QSet<qint64> &folders, const QSet<qint64> &accounts);
    void kick(qint64 account);
    qint64 storeOutgoing(const QVariantMap &draft, bool send);

    Store &m_store;
    Accounts &m_accounts;
    QDBusConnection m_systemBus;
    QHash<qint64, ImapRun *> m_runs;
    int m_pending = 0; // accounts waiting for their credentials
    bool m_complete = true;
    bool m_metered = false;
    QSet<qint64> m_again;
    QSet<qint64> m_hinted;
    QHash<qint64, Backoff> m_backoff;
    std::function<qint64()> m_slept;
    // m_slept() when the last run began.
    qint64 m_sleptAtStart = 0;
    // Accounts the last look in the background did not (fully) get to.
    QSet<qint64> m_behind;
    qint64 m_lastTrim = 0;
};

}
