// SPDX-FileCopyrightText: 2026 masterxq
// SPDX-License-Identifier: GPL-3.0-or-later

#include "accounts.h"
#include "store.h"

#include <QDBusConnectionInterface>
#include <QDBusMessage>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>
#include <QDBusServiceWatcher>
#include <QDBusUnixFileDescriptor>
#include <QDBusVariant>
#include <QLoggingCategory>

#include <poll.h>
#include <unistd.h>

#include <memory>

Q_LOGGING_CATEGORY(POSTLING_ACCOUNTS, "postling.accounts", QtInfoMsg)

namespace Postling
{

namespace
{

const QString Service = QStringLiteral("org.kde.KOnlineAccounts");
const QString ManagerPath = QStringLiteral("/org/kde/KOnlineAccounts");
const QString ManagerInterface = QStringLiteral("org.kde.KOnlineAccounts.Manager");
const QString AccountInterface = QStringLiteral("org.kde.KOnlineAccounts.Account");
const QString ImapInterface = QStringLiteral("org.kde.KOnlineAccounts.IMAP");
const QString SmtpInterface = QStringLiteral("org.kde.KOnlineAccounts.SMTP");
const QString AccountsPrefix = QStringLiteral("/org/kde/KOnlineAccounts/Accounts/");
const QString Properties = QStringLiteral("org.freedesktop.DBus.Properties");
const QString ImapType = QStringLiteral("imap");

// The password arrives through a pipe; it is short and written at once.
bool readAll(int fd, QByteArray *out)
{
    char buffer[4096];
    for (;;) {
        pollfd p{fd, POLLIN, 0};
        if (poll(&p, 1, 5000) <= 0) {
            return false;
        }
        const ssize_t n = read(fd, buffer, sizeof buffer);
        if (n < 0) {
            return false;
        }
        if (n == 0) {
            return true;
        }
        out->append(buffer, n);
    }
}

bool isUnknownObject(const QDBusError &error)
{
    return error.type() == QDBusError::UnknownObject || error.type() == QDBusError::UnknownInterface;
}

}

Accounts::Accounts(Store &store, const QDBusConnection &bus, QObject *parent)
    : QObject(parent)
    , m_store(store)
    , m_bus(bus)
{
    // The signal is addressed to the application; at the creation of an
    // account it comes without arguments.
    m_bus.connect(Service, ManagerPath, ManagerInterface, QStringLiteral("accountAccessGranted"), this, SLOT(onAccessGranted()));
    m_bus.connect(Service, ManagerPath, ManagerInterface, QStringLiteral("accountRemoved"), this, SLOT(onAccountRemoved(QDBusObjectPath)));
    m_bus.connect(Service, ManagerPath, ManagerInterface, QStringLiteral("accountChanged"), this, SLOT(onAccountChanged(QDBusObjectPath)));

    m_watcher = new QDBusServiceWatcher(Service, m_bus, QDBusServiceWatcher::WatchForOwnerChange, this);
    connect(m_watcher, &QDBusServiceWatcher::serviceOwnerChanged, this, [this](const QString &, const QString &, const QString &owner) {
        m_available = !owner.isEmpty();
        if (m_available) {
            reconcile();
        }
    });
    m_available = m_bus.interface() && m_bus.interface()->isServiceRegistered(Service);
    if (m_available) {
        reconcile();
    }
}

void Accounts::reconcile()
{
    // KOnlineAccounts knows applications by their connection; it forgets
    // them when it restarts. Registering again is harmless.
    QDBusMessage reg = QDBusMessage::createMethodCall(Service, ManagerPath, ManagerInterface, QStringLiteral("registerApp"));
    reg.setArguments({QString::fromLatin1(ServiceAppId)});
    auto *watcher = new QDBusPendingCallWatcher(m_bus.asyncCall(reg), this);
    connect(watcher, &QDBusPendingCallWatcher::finished, this, [this](QDBusPendingCallWatcher *w) {
        w->deleteLater();
        if (w->isError()) {
            qCWarning(POSTLING_ACCOUNTS) << "registerApp failed:" << w->error().message();
            return;
        }
        listAccounts();
    });
}

void Accounts::listAccounts()
{
    QDBusMessage get = QDBusMessage::createMethodCall(Service, ManagerPath, Properties, QStringLiteral("Get"));
    get.setArguments({ManagerInterface, QStringLiteral("accounts")});
    auto *watcher = new QDBusPendingCallWatcher(m_bus.asyncCall(get), this);
    connect(watcher, &QDBusPendingCallWatcher::finished, this, [this](QDBusPendingCallWatcher *w) {
        w->deleteLater();
        const QDBusPendingReply<QDBusVariant> reply = *w;
        if (reply.isError()) {
            qCWarning(POSTLING_ACCOUNTS) << "cannot list accounts:" << reply.error().message();
            return;
        }
        QList<QDBusObjectPath> paths;
        reply.value().variant().value<QDBusArgument>() >> paths;
        QStringList listed;
        for (const QDBusObjectPath &p : std::as_const(paths)) {
            listed.append(p.path());
            checkAccount(p.path(), true);
        }
        // Accounts known here but not listed: removed while the service did
        // not run, or access withdrawn.
        const QList<Store::Account> accounts = m_store.accounts();
        for (const Store::Account &a : accounts) {
            if (!listed.contains(AccountsPrefix + a.koaId)) {
                checkAccount(AccountsPrefix + a.koaId, false);
            }
        }
    });
}

void Accounts::checkAccount(const QString &path, bool listed)
{
    QDBusMessage getAll = QDBusMessage::createMethodCall(Service, path, Properties, QStringLiteral("GetAll"));
    getAll.setArguments({AccountInterface});
    auto *watcher = new QDBusPendingCallWatcher(m_bus.asyncCall(getAll), this);
    connect(watcher, &QDBusPendingCallWatcher::finished, this, [this, path, listed](QDBusPendingCallWatcher *w) {
        w->deleteLater();
        const QDBusPendingReply<QVariantMap> reply = *w;
        const QString koaId = path.mid(AccountsPrefix.size());
        const qint64 local = m_store.accountForKoaId(koaId);
        if (reply.isError()) {
            if (local && isUnknownObject(reply.error())) {
                qCInfo(POSTLING_ACCOUNTS) << "account" << koaId << "is gone";
                removeLocal(local);
            }
            return;
        }
        if (!listed) {
            if (local) {
                m_store.setAccountState(local, AccountState::AccessDenied, QStringLiteral("KOnlineAccounts does not list the account for the mail service"));
                Q_EMIT accountChanged(local);
            }
            return;
        }
        const QVariantMap props = reply.value();
        const bool offersMail = props.value(QStringLiteral("types")).toStringList().contains(ImapType);
        if (local && !offersMail && props.contains(QStringLiteral("types"))) {
            // Mail was switched off for the account in the settings.
            qCInfo(POSTLING_ACCOUNTS) << "account" << koaId << "no longer offers mail - removing its messages here";
            removeLocal(local);
            return;
        }
        if (!offersMail) {
            return;
        }
        const QString email = props.value(QStringLiteral("displayName")).toString();
        if (local) {
            m_store.setAccountEmail(local, email);
            Q_EMIT accountChanged(local);
            return;
        }
        const qint64 id = m_store.addAccount(koaId, email);
        if (!id) {
            qCWarning(POSTLING_ACCOUNTS) << "cannot add account" << koaId << m_store.errorText();
            return;
        }
        qCInfo(POSTLING_ACCOUNTS) << "mail account" << koaId << "added as" << id;
        Q_EMIT accountAdded(id);
    });
}

void Accounts::removeLocal(qint64 account)
{
    if (!m_store.removeAccount(account)) {
        qCWarning(POSTLING_ACCOUNTS) << "cannot remove account" << account << m_store.errorText();
        return;
    }
    Q_EMIT accountRemoved(account);
}

void Accounts::onAccessGranted()
{
    listAccounts();
}

void Accounts::onAccountChanged(const QDBusObjectPath &path)
{
    if (path.path().startsWith(AccountsPrefix)) {
        listAccounts();
    }
}

void Accounts::onAccountRemoved(const QDBusObjectPath &path)
{
    const QString p = path.path();
    if (!p.startsWith(AccountsPrefix)) {
        return;
    }
    const qint64 local = m_store.accountForKoaId(p.mid(AccountsPrefix.size()));
    if (local) {
        qCInfo(POSTLING_ACCOUNTS) << "KOnlineAccounts removed account" << p << "- removing its messages here";
        removeLocal(local);
    }
}

void Accounts::credentials(qint64 account, Protocol protocol, std::function<void(const Credentials &)> done)
{
    const QString koaId = m_store.account(account).koaId;
    if (!m_available || koaId.isEmpty()) {
        Credentials c;
        c.error = Credentials::Error::Unavailable;
        c.message = QStringLiteral("KOnlineAccounts is not running");
        done(c);
        return;
    }
    const QString path = AccountsPrefix + koaId;
    const QString interface = protocol == Protocol::Imap ? ImapInterface : SmtpInterface;

    struct State {
        Credentials c;
        int outstanding = 2;
        QByteArray password;
        std::function<void(const Credentials &)> done;
    };
    auto state = std::make_shared<State>();
    state->done = std::move(done);
    auto finish = [state](const QDBusError &error) {
        if (error.isValid() && state->c.error == Credentials::Error::None) {
            const bool denied = error.type() == QDBusError::AccessDenied;
            state->c.error = denied ? Credentials::Error::AccessDenied : Credentials::Error::Unavailable;
            state->c.message = QStringLiteral("KOnlineAccounts: ") + error.message();
        }
        if (--state->outstanding > 0) {
            return;
        }
        if (state->c.error == Credentials::Error::None && (state->c.server.host.isEmpty() || state->c.server.userName.isEmpty())) {
            state->c.error = Credentials::Error::AccessDenied;
            state->c.message = QStringLiteral("KOnlineAccounts gave no server or user name");
        }
        state->c.server.password = QString::fromUtf8(state->password);
        state->password.fill(0);
        state->password.clear();
        state->done(state->c);
        state->c.server.password.fill(QChar(0));
    };

    QDBusMessage getAll = QDBusMessage::createMethodCall(Service, path, Properties, QStringLiteral("GetAll"));
    getAll.setArguments({interface});
    auto *props = new QDBusPendingCallWatcher(m_bus.asyncCall(getAll), this);
    connect(props, &QDBusPendingCallWatcher::finished, this, [state, finish](QDBusPendingCallWatcher *w) {
        w->deleteLater();
        const QDBusPendingReply<QVariantMap> reply = *w;
        if (!reply.isError()) {
            const QVariantMap p = reply.value();
            state->c.server.host = p.value(QStringLiteral("hostname")).toString();
            state->c.server.port = p.value(QStringLiteral("port")).toInt();
            state->c.server.userName = p.value(QStringLiteral("username")).toString();
            state->c.server.socketType = p.value(QStringLiteral("socketType")).toString();
            state->c.server.authenticationType = p.value(QStringLiteral("authenticationType")).toString();
        }
        finish(reply.isError() ? reply.error() : QDBusError());
    });

    const QDBusMessage call = QDBusMessage::createMethodCall(Service, path, interface, QStringLiteral("password"));
    auto *password = new QDBusPendingCallWatcher(m_bus.asyncCall(call), this);
    connect(password, &QDBusPendingCallWatcher::finished, this, [state, finish](QDBusPendingCallWatcher *w) {
        w->deleteLater();
        const QDBusPendingReply<QDBusUnixFileDescriptor> reply = *w;
        if (reply.isError()) {
            finish(reply.error());
            return;
        }
        if (!readAll(reply.value().fileDescriptor(), &state->password)) {
            finish(QDBusError(QDBusError::Failed, QStringLiteral("cannot read the password")));
            return;
        }
        finish(QDBusError());
    });
}

bool Accounts::requestAccount(const QString &parentWindow)
{
    if (!m_available) {
        return false;
    }
    QDBusMessage call = QDBusMessage::createMethodCall(Service, ManagerPath, ManagerInterface, QStringLiteral("requestAccount"));
    call.setArguments({QStringList{ImapType}, parentWindow});
    m_bus.asyncCall(call);
    return true;
}

}

#include "moc_accounts.cpp"
