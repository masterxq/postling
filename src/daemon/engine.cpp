// SPDX-FileCopyrightText: 2026 masterxq
// SPDX-License-Identifier: GPL-3.0-or-later

#include "engine.h"
#include "mime.h"
#include "settings.h"

#include <QDBusMessage>
#include <QDBusObjectPath>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>
#include <QDBusVariant>
#include <QDateTime>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QMimeDatabase>
#include <QLoggingCategory>

#include <ctime>

Q_DECLARE_LOGGING_CATEGORY(POSTLING_SYNC)

namespace Postling
{

namespace
{
const QString NmService = QStringLiteral("org.freedesktop.NetworkManager");
const QString NmPath = QStringLiteral("/org/freedesktop/NetworkManager");
const QString Properties = QStringLiteral("org.freedesktop.DBus.Properties");

// How long a server has for each answer while the display is off. Who does
// not make it gets a new connection in the next window.
constexpr int DarkAnswerMs = 5000;
// KIMAP tells about a text only when all of it is there: longer ones could
// take more than that on a slow connection, and wait for the display.
constexpr qint64 DarkTextBytes = 64 * 1024;

qint64 clockMs(clockid_t clock)
{
    timespec ts{};
    clock_gettime(clock, &ts);
    return qint64(ts.tv_sec) * 1000 + ts.tv_nsec / 1000000;
}

// Seconds since the system was started, also those it slept.
qint64 bootSeconds()
{
    return clockMs(CLOCK_BOOTTIME) / 1000;
}

// NM_METERED_YES and NM_METERED_GUESS_YES
bool isMetered(uint value)
{
    return value == 1 || value == 3;
}
}

Engine::Engine(Store &store, Accounts &accounts, const QDBusConnection &systemBus, QObject *parent)
    : QObject(parent)
    , m_store(store)
    , m_accounts(accounts)
    , m_systemBus(systemBus)
    , m_slept([] {
        return clockMs(CLOCK_BOOTTIME) - clockMs(CLOCK_MONOTONIC);
    })
{
    m_systemBus.connect(NmService, NmPath, Properties, QStringLiteral("PropertiesChanged"), this, SLOT(onNetworkProperties(QString, QVariantMap, QStringList)));
    QDBusMessage get = QDBusMessage::createMethodCall(NmService, NmPath, Properties, QStringLiteral("Get"));
    get.setArguments({NmService, QStringLiteral("Metered")});
    auto *watcher = new QDBusPendingCallWatcher(m_systemBus.asyncCall(get), this);
    connect(watcher, &QDBusPendingCallWatcher::finished, this, [this](QDBusPendingCallWatcher *w) {
        w->deleteLater();
        const QDBusPendingReply<QDBusVariant> reply = *w;
        if (!reply.isError()) {
            m_metered = isMetered(reply.value().variant().toUInt());
        }
    });

    connect(&m_accounts, &Accounts::accountAdded, this, [this](qint64 account) {
        syncAccount(account, Why::User);
    });
    connect(&m_accounts, &Accounts::accountChanged, this, [this](qint64 account) {
        // Perhaps with the right server or password now.
        m_backoff.remove(account);
    });
    connect(&m_accounts, &Accounts::accountRemoved, this, [this](qint64 account) {
        m_backoff.remove(account);
        m_behind.remove(account);
        if (ImapRun *run = m_runs.value(account)) {
            run->stop();
        }
    });
}

void Engine::onNetworkProperties(const QString &interface, const QVariantMap &changed, const QStringList &)
{
    if (interface != NmService) {
        return;
    }
    if (changed.contains(QStringLiteral("Metered"))) {
        m_metered = isMetered(changed.value(QStringLiteral("Metered")).toUInt());
    }
    const QString primary = changed.value(QStringLiteral("PrimaryConnection")).value<QDBusObjectPath>().path();
    if (primary.size() > 1) {
        // Whoever refused the login may have been a portal of that network.
        m_backoff.clear();
        Q_EMIT networkChanged();
    }
}

SyncPolicy Engine::policy(Why why, qint64 deadline) const
{
    const Settings settings = Settings::read();
    SyncPolicy p;
    p.deadline = deadline;
    const qint64 now = QDateTime::currentSecsSinceEpoch();
    p.bodySince = settings.textDays > 0 ? now - qint64(settings.textDays) * 86400 : 1;
    p.maxTextBytes = qint64(settings.maxTextKiB) * 1024;
    if (m_metered && settings.saveOnMetered) {
        // New messages and their text, but no catching up on old ones.
        p.headersPerFolder = 200;
        p.bodiesPerFolder = 50;
        p.maxTextBytes = qMin<qint64>(p.maxTextBytes, 64 * 1024);
        p.bodySince = qMax(p.bodySince, now - 7 * 86400);
    } else if (why == Why::Tasks) {
        p.tasksOnly = true;
        p.headersPerFolder = 1000;
        p.bodiesPerFolder = 100;
    } else if (why == Why::Background) {
        p.headersPerFolder = 1000;
        p.bodiesPerFolder = 100;
    } else {
        p.headersPerFolder = 5000;
        p.bodiesPerFolder = 500;
    }
    return p;
}

void Engine::hint(qint64 account)
{
    if (m_runs.contains(account)) {
        m_hinted.insert(account);
    } else {
        syncAccount(account, Why::Background);
    }
}

void Engine::reached(qint64 account)
{
    const bool cut = interrupted();
    if (cut) {
        // The display is on again, and there is a network: what the sleep
        // interrupted is not waited for.
        abort(true);
    }
    const bool failing = m_backoff.remove(account);
    if (failing || cut || m_behind.contains(account)) {
        hint(account);
    }
}

void Engine::missed()
{
    const QList<Store::Account> accounts = m_store.accounts();
    for (const Store::Account &a : accounts) {
        m_behind.insert(a.id);
    }
}

void Engine::syncAll(Why why, qint64 deadline)
{
    startAll(why, deadline, false, [](qint64) {
        return true;
    });
}

bool Engine::interrupted() const
{
    // The two clocks are not read at the same moment.
    return busy() && m_slept() - m_sleptAtStart > 100;
}

void Engine::syncDark(qint64 deadline)
{
    // What was still going on when the system fell asleep has a dead
    // connection by now and would only be in the way.
    ++m_pending; // not idle in between
    abort(true);
    --m_pending;
    const qint64 now = bootSeconds();
    startAll(Why::Background, deadline, true, [this, now](qint64 account) {
        const Backoff backoff = m_backoff.value(account);
        if (backoff.due(now)) {
            return true;
        }
        m_behind.insert(account);
        qCInfo(POSTLING_SYNC) << "account" << account << "left alone after" << backoff.failures() << "refused logins, tried every" << backoff.pauseS() / 60 << "min";
        return false;
    });
}

void Engine::startAll(Why why, qint64 deadline, bool dark, const std::function<bool(qint64)> &wanted)
{
    if (!busy()) {
        m_complete = true;
    }
    // Not idle before all are started, also when one fails at once.
    ++m_pending;
    const QList<Store::Account> accounts = m_store.accounts();
    for (const Store::Account &a : accounts) {
        if (wanted(a.id)) {
            start(a.id, why, deadline, 0, dark);
        }
    }
    --m_pending;
    checkIdle();
}

void Engine::syncAccount(qint64 account, Why why, qint64 deadline, qint64 folder)
{
    start(account, why, deadline, folder, false);
}

void Engine::start(qint64 account, Why why, qint64 deadline, qint64 folder, bool dark)
{
    if (m_runs.contains(account)) {
        return;
    }
    if (!busy()) {
        m_complete = true;
    }
    m_sleptAtStart = m_slept();
    ++m_pending;
    m_accounts.credentials(account, Accounts::Protocol::Imap, [this, account, why, deadline, folder, dark](const Accounts::Credentials &c) {
        --m_pending;
        if (dark && deadline && QDateTime::currentMSecsSinceEpoch() >= deadline) {
            // The answer took all the time there was, the system may be
            // about to sleep.
            m_behind.insert(account);
            m_complete = false;
            checkIdle();
            return;
        }
        if (c.error != Accounts::Credentials::Error::None) {
            const bool denied = c.error == Accounts::Credentials::Error::AccessDenied;
            m_behind.insert(account);
            m_store.setAccountState(account, denied ? AccountState::AccessDenied : AccountState::Failed, c.message);
            Q_EMIT accountStateChanged(account);
            checkIdle();
            return;
        }
        if (m_runs.contains(account)) {
            checkIdle();
            return;
        }
        SyncPolicy p = policy(why, deadline);
        p.folder = folder;
        if (dark) {
            p.answerMs = DarkAnswerMs;
            p.maxTextBytes = qMin(p.maxTextBytes, DarkTextBytes);
        }
        auto *run = new ImapRun(m_store, account, c.server, p, this);
        m_runs.insert(account, run);
        connect(run, &ImapRun::foldersChanged, this, &Engine::foldersChanged);
        connect(run, &ImapRun::folderChanged, this, &Engine::folderChanged);
        connect(run, &ImapRun::bodyFetched, this, &Engine::bodyFetched);
        connect(run, &ImapRun::partFetched, this, &Engine::partFetched);
        connect(run, &ImapRun::sent, this, &Engine::sent);
        connect(run, &ImapRun::searchDone, this, &Engine::searchDone);
        run->setSmtpProvider([this, account](ImapRun::SmtpAnswer answer) {
            m_accounts.credentials(account, Accounts::Protocol::Smtp, [answer](const Accounts::Credentials &c) {
                answer(c.error == Accounts::Credentials::Error::None, c.server, c.message);
            });
        });
        connect(run, &ImapRun::finished, this, [this, account, run, tasksOnly = p.tasksOnly](AccountState state, const QString &, bool complete) {
            m_runs.remove(account);
            if (state == AccountState::Ok) {
                m_backoff.remove(account);
            } else if (state == AccountState::LoginFailed) {
                m_backoff[account].failed(bootSeconds());
            }
            if (state != AccountState::Ok || run->wasCut()) {
                m_behind.insert(account);
            } else if (!tasksOnly) {
                m_behind.remove(account);
            }
            m_complete = m_complete && complete && state == AccountState::Ok;
            // The user did something while a run of a window was at work, and
            // that one ended early.
            const bool follow = state != AccountState::Ok || run->wasCut() ? run->dark() && m_again.remove(account) : false;
            // Nobody waits for a fetch longer than a run.
            const QList<Store::Operation> fetches = follow ? QList<Store::Operation>() : m_store.takeFetches(account);
            for (const Store::Operation &o : fetches) {
                if (o.kind == OperationKind::FetchBody) {
                    Q_EMIT bodyFetched(o.message, false);
                } else if (o.kind == OperationKind::Search) {
                    Q_EMIT searchDone(o.folder, o.text, {});
                } else {
                    Q_EMIT partFetched(o.message, o.text, QString());
                }
            }
            Q_EMIT syncingChanged(account, false);
            Q_EMIT accountStateChanged(account);
            if (follow) {
                syncAccount(account, Why::Tasks);
            } else if (state == AccountState::Ok && m_again.remove(account) && m_store.hasOperations(account)) {
                // Queued while the run was logging out.
                syncAccount(account, Why::Tasks);
            } else if ((state == AccountState::Ok || !run->dark()) && m_hinted.remove(account)) {
                // The run may have looked before the change, or hung on the
                // network before this one.
                syncAccount(account, Why::Background);
            }
            checkIdle();
        });
        Q_EMIT syncingChanged(account, true);
        run->start();
    });
}

QSet<qint64> Engine::accountsOf(const QList<qint64> &messages)
{
    QSet<qint64> accounts;
    for (qint64 message : messages) {
        if (const qint64 account = m_store.messageRef(message).account) {
            accounts.insert(account);
        }
    }
    return accounts;
}

void Engine::queued(const QSet<qint64> &folders, const QSet<qint64> &accounts)
{
    for (qint64 folder : folders) {
        Q_EMIT folderChanged(folder);
    }
    for (qint64 account : accounts) {
        kick(account);
    }
}

void Engine::kick(qint64 account)
{
    if (m_runs.contains(account)) {
        // The run looks at the queue once more before it ends; if it is
        // past that, another one follows.
        m_again.insert(account);
        return;
    }
    syncAccount(account, Why::Tasks);
}

void Engine::setFlags(const QList<qint64> &messages, int set, int clear)
{
    const QSet<qint64> accounts = accountsOf(messages);
    QSet<qint64> folders;
    if (!m_store.queueFlags(messages, set, clear, &folders)) {
        qCWarning(POSTLING_SYNC) << "cannot queue:" << m_store.errorText();
    }
    queued(folders, accounts);
}

void Engine::move(const QList<qint64> &messages, qint64 folder)
{
    const QSet<qint64> accounts = accountsOf(messages);
    QSet<qint64> folders;
    if (!m_store.queueMove(messages, folder, &folders)) {
        qCWarning(POSTLING_SYNC) << "cannot queue:" << m_store.errorText();
    }
    queued(folders, accounts);
}

bool Engine::moveToRole(const QList<qint64> &messages, FolderRole role)
{
    QHash<qint64, QList<qint64>> byFolder;
    for (qint64 message : messages) {
        const Store::MessageRef m = m_store.messageRef(message);
        if (!m.id) {
            continue;
        }
        const qint64 target = m_store.folderByRole(m.account, role);
        if (!target) {
            return false;
        }
        byFolder[target].append(message);
    }
    for (auto it = byFolder.constBegin(); it != byFolder.constEnd(); ++it) {
        move(it.value(), it.key());
    }
    return true;
}

void Engine::remove(const QList<qint64> &messages)
{
    const QSet<qint64> accounts = accountsOf(messages);
    QHash<qint64, QList<qint64>> toTrash;
    QList<qint64> forGood;
    for (qint64 message : messages) {
        const Store::MessageRef m = m_store.messageRef(message);
        if (!m.id) {
            continue;
        }
        const qint64 trash = m_store.folderByRole(m.account, FolderRole::Trash);
        // Drafts and unsent messages are thrown away, not kept in the trash.
        const FolderRole role = m_store.folder(m.folder).role;
        if (trash && trash != m.folder && role != FolderRole::Drafts && role != FolderRole::Outbox) {
            toTrash[trash].append(message);
        } else {
            forGood.append(message);
        }
    }
    QSet<qint64> folders;
    for (auto it = toTrash.constBegin(); it != toTrash.constEnd(); ++it) {
        m_store.queueMove(it.value(), it.key(), &folders);
    }
    if (!forGood.isEmpty()) {
        m_store.queueExpunge(forGood, &folders);
    }
    queued(folders, accounts);
}

qint64 Engine::storeOutgoing(const QVariantMap &draft, bool send)
{
    const Store::Account account = m_store.account(draft.value(QStringLiteral("account")).toLongLong());
    if (!account.id) {
        return 0;
    }
    Mime::Outgoing out;
    out.fromName = draft.value(QStringLiteral("fromName")).toString();
    out.fromAddress = account.email;
    out.to = draft.value(QStringLiteral("to")).toString();
    out.cc = draft.value(QStringLiteral("cc")).toString();
    out.bcc = draft.value(QStringLiteral("bcc")).toString();
    out.replyTo = draft.value(QStringLiteral("replyTo")).toString();
    out.subject = draft.value(QStringLiteral("subject")).toString();
    out.text = draft.value(QStringLiteral("text")).toString();
    const qint64 original = draft.value(QStringLiteral("original")).toLongLong();
    const QString how = draft.value(QStringLiteral("how")).toString();
    if (original && how == QLatin1String("reply")) {
        Statement q(m_store.database(), "SELECT message_id, refs FROM message WHERE id = ?");
        q.bind(1, original);
        if (q.step() == Statement::Row) {
            out.inReplyTo = q.text(0);
            out.references = q.text(1).split(QLatin1Char(' '), Qt::SkipEmptyParts);
        }
    }
    QList<Store::LocalFile> files;
    const QMimeDatabase mimes;
    const QStringList paths = draft.value(QStringLiteral("attachments")).toStringList();
    for (const QString &path : paths) {
        const QFileInfo info(path);
        if (!info.isFile() || !info.isReadable()) {
            qCWarning(POSTLING_SYNC) << "attachment" << path << "cannot be read";
            return 0;
        }
        const QString type = mimes.mimeTypeForFile(path).name();
        out.attachments.append({path, info.fileName(), type});
        files.append({path, info.fileName(), type, info.size()});
    }

    qint64 folder = send ? 0 : m_store.folderByRole(account.id, FolderRole::Drafts);
    // An account without a folder for drafts keeps them here only.
    const bool upload = folder != 0;
    if (!folder) {
        folder = m_store.outbox(account.id);
    }
    Header header;
    const QByteArray raw = Mime::build(out, &header);
    header.flags = send ? Seen : (Seen | Draft);
    const qint64 row = m_store.addLocal(folder, header, raw, out.text, Mime::preview(out.text), files);
    if (!row) {
        qCWarning(POSTLING_SYNC) << "cannot store the message:" << m_store.errorText();
        return 0;
    }
    // The attachments stay with the message, so that it can be opened and
    // changed after the files they came from are gone.
    for (int i = 0; i < files.size(); ++i) {
        const QString target = partFile(row, QStringLiteral("L%1").arg(i + 1), files.at(i).name);
        QDir().mkpath(QFileInfo(target).absolutePath());
        if (QFileInfo(files.at(i).path) != QFileInfo(target)) {
            QFile::remove(target);
            QFile::copy(files.at(i).path, target);
        }
    }
    QSet<qint64> folders{folder};
    if (send) {
        m_store.queueSend(row, original, how);
    } else if (upload) {
        m_store.queueAppend(row);
    }
    if (const qint64 replaces = draft.value(QStringLiteral("replaces")).toLongLong()) {
        m_store.queueExpunge({replaces}, &folders);
    }
    queued(folders, {account.id});
    return row;
}

qint64 Engine::saveDraft(const QVariantMap &draft)
{
    return storeOutgoing(draft, false);
}

qint64 Engine::send(const QVariantMap &draft)
{
    return storeOutgoing(draft, true);
}

void Engine::searchServer(qint64 folder, const QString &text)
{
    if (text.trimmed().isEmpty()) {
        return;
    }
    QSet<qint64> accounts;
    if (folder > 0) {
        if (m_store.queueSearch(folder, text.trimmed())) {
            accounts.insert(m_store.folder(folder).account);
        } else {
            Q_EMIT searchDone(folder, text, {});
        }
    } else {
        for (const Store::Account &a : m_store.accounts()) {
            for (const Store::Folder &f : m_store.folders(a.id)) {
                if (f.sync && f.selectable && f.role != FolderRole::Outbox && m_store.queueSearch(f.id, text.trimmed())) {
                    accounts.insert(a.id);
                }
            }
        }
    }
    for (qint64 account : std::as_const(accounts)) {
        kick(account);
    }
}

void Engine::fetchBody(qint64 message)
{
    const Store::MessageRef m = m_store.messageRef(message);
    if (!m.uid || !m_store.queueFetch(OperationKind::FetchBody, message, QString())) {
        Q_EMIT bodyFetched(message, false);
        return;
    }
    kick(m.account);
}

void Engine::fetchPart(qint64 message, const QString &partId)
{
    const Store::MessageRef m = m_store.messageRef(message);
    if (!m.uid || !m_store.queueFetch(OperationKind::FetchPart, message, partId)) {
        Q_EMIT partFetched(message, partId, QString());
        return;
    }
    kick(m.account);
}

void Engine::syncFolder(qint64 folder)
{
    const Store::Folder f = m_store.folder(folder);
    if (f.id && !m_runs.contains(f.account)) {
        syncAccount(f.account, Why::Tasks, 0, folder);
    }
}

void Engine::stopAll()
{
    for (ImapRun *run : std::as_const(m_runs)) {
        run->stop();
    }
}

void Engine::abort(bool connectionsDead)
{
    // A run that ends leaves m_runs.
    const QList<ImapRun *> runs = m_runs.values();
    for (ImapRun *run : runs) {
        if (!connectionsDead && !run->dark()) {
            continue;
        }
        // No other look follows it, and after a sleep the next one does what
        // is queued as well.
        m_hinted.remove(run->account());
        if (connectionsDead) {
            m_again.remove(run->account());
        }
        run->abort(connectionsDead);
    }
}

void Engine::trimStorage()
{
    // Texts fetched in this run are not thrown out again at once: the
    // policy fetches the newest first, and the oldest go here. Headers are
    // never removed, so new mail always arrives.
    // Files of messages that are gone.
    const QStringList kept = QDir(partsPath()).entryList(QDir::Dirs | QDir::NoDotAndDotDot);
    for (const QString &name : kept) {
        bool number = false;
        const qint64 row = name.toLongLong(&number);
        if (number && !m_store.messageRef(row).id) {
            QDir(partsPath() + QLatin1Char('/') + name).removeRecursively();
        }
    }
    const qint64 limit = qint64(Settings::read().cacheMiB) * 1024 * 1024;
    qint64 files = 0;
    QDirIterator it(partsPath(), QDir::Files, QDirIterator::Subdirectories);
    while (it.hasNext()) {
        it.next();
        files += it.fileInfo().size();
    }
    qint64 over = m_store.bodyBytes() + files - limit;
    if (over <= 0) {
        return;
    }
    qCInfo(POSTLING_SYNC) << "texts and attachments are" << over / 1024 << "KiB over the limit, removing the oldest";
    // Attachments first: they are large and rarely looked at twice.
    for (const Store::LocalPart &part : m_store.localParts(2000)) {
        if (over <= 0) {
            break;
        }
        const QString file = partFile(part.message, part.partId, part.name);
        const qint64 size = QFileInfo(file).size();
        if (QFile::remove(file) || !QFileInfo::exists(file)) {
            m_store.setPartLocal(part.message, part.partId, false);
            over -= size;
        }
    }
    if (over > 0) {
        m_store.dropOldBodies(over);
    }
}

void Engine::checkIdle()
{
    if (!busy()) {
        Q_EMIT idle(m_complete);
        // Nobody waits for this.
        const qint64 now = QDateTime::currentSecsSinceEpoch();
        if (now - m_lastTrim > 3600) {
            m_lastTrim = now;
            trimStorage();
        }
    }
}

}

#include "moc_engine.cpp"
