// SPDX-FileCopyrightText: 2026 masterxq
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "imaprun.h"

#include <QDBusConnection>
#include <QDBusObjectPath>
#include <QObject>

#include <functional>

class QDBusServiceWatcher;

namespace Postling
{
class Store;

/*
 * The accounts of KOnlineAccounts (org.kde.KOnlineAccounts) that offer IMAP
 * and that the service may use. The service registers as the application
 * io.github.masterxq.postlingd. Accounts appear in the store when access is
 * granted and leave it, with their messages and without touching the server,
 * when KOnlineAccounts removes them or mail is switched off for them. Server
 * settings and passwords are read for every run and not kept.
 */
class Accounts : public QObject
{
    Q_OBJECT

public:
    enum class Protocol {
        Imap,
        Smtp,
    };

    struct Credentials {
        enum class Error {
            None,
            AccessDenied, // access not granted (any more)
            Unavailable, // KOnlineAccounts not running, account gone, no answer
        };
        Error error = Error::None;
        QString message;
        Server server;
    };

    Accounts(Store &store, const QDBusConnection &bus, QObject *parent = nullptr);

    bool isAvailable() const
    {
        return m_available;
    }
    // Lists the accounts again (also done whenever KOnlineAccounts appears
    // or grants access).
    void reconcile();
    void credentials(qint64 account, Protocol protocol, std::function<void(const Credentials &)> done);
    // Lets the user pick or create a mail account in KOnlineAccounts.
    bool requestAccount(const QString &parentWindow);

Q_SIGNALS:
    void accountAdded(qint64 account);
    void accountRemoved(qint64 account);
    // Server or user name of the account may have changed.
    void accountChanged(qint64 account);

private Q_SLOTS:
    void onAccessGranted();
    void onAccountRemoved(const QDBusObjectPath &path);
    void onAccountChanged(const QDBusObjectPath &path);

private:
    void listAccounts();
    void checkAccount(const QString &path, bool listed);
    void removeLocal(qint64 account);

    Store &m_store;
    QDBusConnection m_bus;
    QDBusServiceWatcher *m_watcher = nullptr;
    bool m_available = false;
};

}
