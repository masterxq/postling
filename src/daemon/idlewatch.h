// SPDX-FileCopyrightText: 2026 masterxq
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "accounts.h"

#include <QDBusConnection>
#include <QHash>
#include <QObject>
#include <QTimer>

namespace KIMAP
{
class IdleJob;
class Session;
}

namespace Postling
{
class Store;

/*
 * While the system is awake, the server says at once when something changes
 * in an inbox (IMAP IDLE): one connection per account that does nothing but
 * wait. What it hears is a hint only; the change itself is fetched by a
 * run as any other.
 *
 * The connections are there from the moment the display comes on until the
 * system goes to sleep. They are closed before the sleep, so that nothing
 * the server sends on them wakes the system, and they are not opened in
 * wakeups that leave the display off: there the windows of lull fetch.
 * Without the wake state of the power manager (other desktops) they are
 * there whenever the system does not sleep.
 *
 * A connection that fails is tried again after one, five and then every
 * fifteen minutes, never faster; when the system changes to another network,
 * all are made anew at once, since the old ones may have died silently.
 */
class IdleWatch : public QObject
{
    Q_OBJECT

public:
    IdleWatch(Store &store, Accounts &accounts, const QDBusConnection &sessionBus, const QDBusConnection &systemBus, QObject *parent = nullptr);
    ~IdleWatch() override;

    // Accounts or their folders changed: opens what is missing.
    void update();
    // The system uses another connection than before.
    void networkChanged();

Q_SIGNALS:
    // The server of the account is there and is being waited on.
    void reached(qint64 account);
    // Something changed in the inbox of the account.
    void changed(qint64 account);

private Q_SLOTS:
    void onPrepareForSleep(bool start);
    void onWakeStateChanged(const QString &interface, const QVariantMap &changed, const QStringList &invalidated);

private:
    struct Watcher {
        KIMAP::Session *session = nullptr;
        KIMAP::IdleJob *idle = nullptr;
        // Counts connections: answers of an older one are not for us.
        quint64 generation = 0;
        int failures = 0;
        int messages = -1;
        bool connecting = false;
        QTimer *retry = nullptr;
        QTimer *renew = nullptr;
        QTimer *hint = nullptr;
    };

    void setWanted(bool wanted);
    void readWakeState();
    void applyWakeState(uint state);
    void open(qint64 account);
    void close(qint64 account);
    void failed(qint64 account, const QString &why);
    void drop(Watcher &watcher);
    void idle(qint64 account);

    Store &m_store;
    Accounts &m_accounts;
    QDBusConnection m_sessionBus;
    QDBusConnection m_systemBus;
    QHash<qint64, Watcher> m_watchers;
    bool m_wanted = false;
    bool m_sleeping = false;
    // The power manager tells whether the display is on.
    bool m_wakeState = false;
};

}
