// SPDX-FileCopyrightText: 2026 masterxq
// SPDX-License-Identifier: GPL-3.0-or-later

#include "idlewatch.h"
#include "store.h"

#include <KIMAP/CapabilitiesJob>
#include <KIMAP/IdleJob>
#include <KIMAP/LoginJob>
#include <KIMAP/SelectJob>
#include <KIMAP/Session>

#include <QDBusMessage>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>
#include <QDBusServiceWatcher>
#include <QLoggingCategory>

Q_DECLARE_LOGGING_CATEGORY(POSTLING_SYNC)

namespace Postling
{

namespace
{
const QString PowerService = QStringLiteral("org.kde.Solid.PowerManagement");
const QString PowerPath = QStringLiteral("/org/kde/Solid/PowerManagement");
const QString WakeStateInterface = QStringLiteral("org.kde.Solid.PowerManagement.WakeState");
const QString PropertiesInterface = QStringLiteral("org.freedesktop.DBus.Properties");
// WakeState.State
constexpr uint Awake = 0;
constexpr uint Suspending = 2;
// Servers end an idle connection after half an hour without a word.
constexpr int RenewMs = 24 * 60 * 1000;
// Several changes at once are one hint.
constexpr int HintMs = 2000;
// A new network gets this long to settle.
constexpr int SettleMs = 2000;

int retryMs(int failures)
{
    return (failures <= 1 ? 1 : failures == 2 ? 5 : 15) * 60 * 1000;
}
}

IdleWatch::IdleWatch(Store &store, Accounts &accounts, const QDBusConnection &sessionBus, const QDBusConnection &systemBus, QObject *parent)
    : QObject(parent)
    , m_store(store)
    , m_accounts(accounts)
    , m_sessionBus(sessionBus)
    , m_systemBus(systemBus)
{
    m_systemBus.connect(QStringLiteral("org.freedesktop.login1"),
                        QStringLiteral("/org/freedesktop/login1"),
                        QStringLiteral("org.freedesktop.login1.Manager"),
                        QStringLiteral("PrepareForSleep"),
                        this,
                        SLOT(onPrepareForSleep(bool)));
    m_sessionBus.connect(PowerService,
                         PowerPath,
                         PropertiesInterface,
                         QStringLiteral("PropertiesChanged"),
                         this,
                         SLOT(onWakeStateChanged(QString, QVariantMap, QStringList)));
    auto *power = new QDBusServiceWatcher(PowerService, m_sessionBus, QDBusServiceWatcher::WatchForOwnerChange, this);
    connect(power, &QDBusServiceWatcher::serviceOwnerChanged, this, [this](const QString &, const QString &, const QString &owner) {
        if (owner.isEmpty()) {
            m_wakeState = false;
            if (!m_sleeping) {
                setWanted(true);
            }
        } else {
            readWakeState();
        }
    });
    connect(&m_accounts, &Accounts::accountAdded, this, &IdleWatch::update);
    connect(&m_accounts, &Accounts::accountRemoved, this, &IdleWatch::close);
    connect(&m_accounts, &Accounts::accountChanged, this, [this](qint64 account) {
        close(account);
        update();
    });
    readWakeState();
}

IdleWatch::~IdleWatch()
{
    const QList<qint64> accounts = m_watchers.keys();
    for (qint64 account : accounts) {
        close(account);
    }
}

void IdleWatch::readWakeState()
{
    QDBusMessage get = QDBusMessage::createMethodCall(PowerService, PowerPath, PropertiesInterface, QStringLiteral("Get"));
    get.setArguments({WakeStateInterface, QStringLiteral("State")});
    auto *watcher = new QDBusPendingCallWatcher(m_sessionBus.asyncCall(get), this);
    connect(watcher, &QDBusPendingCallWatcher::finished, this, [this](QDBusPendingCallWatcher *w) {
        w->deleteLater();
        const QDBusPendingReply<QDBusVariant> reply = *w;
        if (reply.isError()) {
            // Nobody tells about the display: a system that runs is awake.
            m_wakeState = false;
            if (!m_sleeping) {
                setWanted(true);
            }
            return;
        }
        m_wakeState = true;
        applyWakeState(reply.value().variant().toUInt());
    });
}

void IdleWatch::onWakeStateChanged(const QString &interface, const QVariantMap &changed, const QStringList &)
{
    if (interface == WakeStateInterface && changed.contains(QStringLiteral("State"))) {
        m_wakeState = true;
        applyWakeState(changed.value(QStringLiteral("State")).toUInt());
    }
}

void IdleWatch::applyWakeState(uint state)
{
    // Dark (display off) changes nothing: before the sleep the connections
    // stay until it begins, in a wakeup without display they stay closed.
    if (state == Awake) {
        m_sleeping = false;
        setWanted(true);
    } else if (state == Suspending) {
        setWanted(false);
    }
}

void IdleWatch::onPrepareForSleep(bool start)
{
    m_sleeping = start;
    if (start) {
        setWanted(false);
    } else if (!m_wakeState) {
        // Nobody tells about the display: awake again is enough.
        setWanted(true);
    }
}

void IdleWatch::setWanted(bool wanted)
{
    if (m_wanted == wanted) {
        return;
    }
    m_wanted = wanted;
    qCInfo(POSTLING_SYNC) << "waiting for changes on the servers:" << wanted;
    update();
}

void IdleWatch::update()
{
    if (!m_wanted) {
        const QList<qint64> accounts = m_watchers.keys();
        for (qint64 account : accounts) {
            close(account);
        }
        return;
    }
    const QList<Store::Account> accounts = m_store.accounts();
    for (const Store::Account &a : accounts) {
        // Not ahead of the wait after a failure.
        const auto it = m_watchers.constFind(a.id);
        if (it == m_watchers.constEnd() || it->failures == 0) {
            open(a.id);
        }
    }
}

void IdleWatch::close(qint64 account)
{
    const auto it = m_watchers.find(account);
    if (it == m_watchers.end()) {
        return;
    }
    Watcher w = *it;
    m_watchers.erase(it);
    delete w.retry;
    delete w.renew;
    delete w.hint;
    if (w.session) {
        // Closing tells the server that nobody listens any more.
        w.session->close();
        w.session->deleteLater();
    }
}

void IdleWatch::drop(Watcher &w)
{
    ++w.generation;
    w.connecting = false;
    w.idle = nullptr;
    w.renew->stop();
    if (w.session) {
        w.session->disconnect(this);
        w.session->close();
        w.session->deleteLater();
        w.session = nullptr;
    }
}

void IdleWatch::networkChanged()
{
    if (!m_wanted) {
        return;
    }
    for (Watcher &w : m_watchers) {
        // The number of messages stays: what came in between is noticed.
        drop(w);
        w.failures = 0;
        w.retry->start(SettleMs);
    }
}

void IdleWatch::failed(qint64 account, const QString &why)
{
    const auto it = m_watchers.find(account);
    if (it == m_watchers.end()) {
        return;
    }
    Watcher &w = *it;
    drop(w);
    ++w.failures;
    qCInfo(POSTLING_SYNC) << "account" << account << "cannot wait for changes:" << why << "- again in" << retryMs(w.failures) / 60000 << "min";
    w.retry->start(retryMs(w.failures));
}

void IdleWatch::open(qint64 account)
{
    if (!m_watchers.contains(account)) {
        Watcher w;
        w.retry = new QTimer(this);
        w.retry->setSingleShot(true);
        connect(w.retry, &QTimer::timeout, this, [this, account] {
            if (m_wanted) {
                open(account);
            }
        });
        // Asked again before the server gives up on a silent connection.
        w.renew = new QTimer(this);
        w.renew->setSingleShot(true);
        connect(w.renew, &QTimer::timeout, this, [this, account] {
            const auto it = m_watchers.find(account);
            if (it != m_watchers.end() && it->idle) {
                it->idle->stop();
            }
        });
        w.hint = new QTimer(this);
        w.hint->setSingleShot(true);
        w.hint->setInterval(HintMs);
        connect(w.hint, &QTimer::timeout, this, [this, account] {
            Q_EMIT changed(account);
        });
        m_watchers.insert(account, w);
    }
    Watcher &w = m_watchers[account];
    if (w.connecting || w.session) {
        return;
    }
    const qint64 inbox = m_store.folderByRole(account, FolderRole::Inbox);
    if (!inbox) {
        // Not fetched yet: the first run brings the folders.
        w.retry->start(retryMs(1));
        return;
    }
    const QString path = m_store.folder(inbox).path;
    w.connecting = true;
    const quint64 generation = ++w.generation;
    m_accounts.credentials(account, Accounts::Protocol::Imap, [this, account, generation, path](const Accounts::Credentials &c) {
        const auto it = m_watchers.find(account);
        if (it == m_watchers.end() || it->generation != generation) {
            return;
        }
        if (c.error != Accounts::Credentials::Error::None) {
            failed(account, c.message);
            return;
        }
        Watcher &w = *it;
        const Server server = c.server;
        w.session = new KIMAP::Session(server.host, quint16(server.port), this);
        w.session->setTimeout(40);
        auto lost = [this, account, generation] {
            const auto it = m_watchers.find(account);
            if (it != m_watchers.end() && it->generation == generation) {
                failed(account, QStringLiteral("no connection"));
            }
        };
        connect(w.session, &KIMAP::Session::connectionFailed, this, lost);
        connect(w.session, &KIMAP::Session::connectionLost, this, lost);

        auto *login = new KIMAP::LoginJob(w.session);
        login->setUserName(server.userName);
        login->setPassword(server.password);
        if (server.socketType.compare(QLatin1String("SSL"), Qt::CaseInsensitive) == 0) {
            login->setEncryptionMode(KIMAP::LoginJob::SSLorTLS);
        } else if (server.socketType.compare(QLatin1String("STARTTLS"), Qt::CaseInsensitive) == 0) {
            login->setEncryptionMode(KIMAP::LoginJob::STARTTLS);
        } else {
            login->setEncryptionMode(KIMAP::LoginJob::Unencrypted);
        }
        const bool oauth = server.authenticationType.contains(QLatin1String("OAuth"), Qt::CaseInsensitive);
        login->setAuthenticationMode(oauth ? KIMAP::LoginJob::XOAuth2 : KIMAP::LoginJob::Plain);
        // A step of the connection that is still the current one; a failed
        // step ends it.
        auto step = [this, account, generation](KJob *job) {
            const auto it = m_watchers.find(account);
            if (it == m_watchers.end() || it->generation != generation) {
                return false;
            }
            if (job->error()) {
                failed(account, job->errorString());
                return false;
            }
            return true;
        };
        connect(login, &KJob::result, this, [this, account, path, step](KJob *job) {
            if (!step(job)) {
                return;
            }
            auto *capabilities = new KIMAP::CapabilitiesJob(m_watchers[account].session);
            connect(capabilities, &KJob::result, this, [this, account, path, step, capabilities](KJob *job) {
                if (!step(job)) {
                    return;
                }
                if (!capabilities->capabilities().contains(QStringLiteral("IDLE"), Qt::CaseInsensitive)) {
                    // Nothing to wait for on this server; the runs fetch.
                    qCInfo(POSTLING_SYNC) << "account" << account << "has a server without IDLE";
                    Watcher &w = m_watchers[account];
                    w.connecting = false;
                    ++w.generation;
                    w.session->disconnect(this);
                    w.session->close();
                    w.session->deleteLater();
                    w.session = nullptr;
                    return;
                }
                auto *select = new KIMAP::SelectJob(m_watchers[account].session);
                select->setMailBox(path);
                select->setOpenReadOnly(true);
                connect(select, &KJob::result, this, [this, account, step, select](KJob *job) {
                    if (!step(job)) {
                        return;
                    }
                    Watcher &w = m_watchers[account];
                    w.connecting = false;
                    w.failures = 0;
                    // What came while nobody listened
                    if (w.messages >= 0 && w.messages != select->messageCount()) {
                        w.hint->start();
                    }
                    w.messages = select->messageCount();
                    idle(account);
                    Q_EMIT reached(account);
                });
                select->start();
            });
            capabilities->start();
        });
        login->start();
    });
}

void IdleWatch::idle(qint64 account)
{
    Watcher &w = m_watchers[account];
    const quint64 generation = w.generation;
    auto *job = new KIMAP::IdleJob(w.session);
    w.idle = job;
    connect(job, &KIMAP::IdleJob::mailBoxStats, this, [this, account, generation](KIMAP::IdleJob *, const QString &, int messageCount, int) {
        const auto it = m_watchers.find(account);
        if (it == m_watchers.end() || it->generation != generation) {
            return;
        }
        if (messageCount != it->messages) {
            it->messages = messageCount;
            it->hint->start();
        }
    });
    connect(job, &KIMAP::IdleJob::mailBoxMessageFlagsChanged, this, [this, account, generation](KIMAP::IdleJob *, qint64) {
        const auto it = m_watchers.find(account);
        if (it != m_watchers.end() && it->generation == generation) {
            it->hint->start();
        }
    });
    connect(job, &KJob::result, this, [this, account, generation](KJob *job) {
        const auto it = m_watchers.find(account);
        if (it == m_watchers.end() || it->generation != generation) {
            return;
        }
        it->idle = nullptr;
        if (job->error()) {
            failed(account, job->errorString());
        } else if (m_wanted) {
            // Stopped to be asked anew.
            idle(account);
        }
    });
    w.renew->start(RenewMs);
    job->start();
}

}
