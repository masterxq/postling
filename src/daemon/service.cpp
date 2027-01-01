// SPDX-FileCopyrightText: 2026 masterxq
// SPDX-License-Identifier: GPL-3.0-or-later

#include "service.h"

#include <QDBusConnection>
#include <QDBusMetaType>
#include <QDateTime>
#include <QLoggingCategory>
#include <QTimer>

Q_LOGGING_CATEGORY(POSTLINGD, "postling.service", QtInfoMsg)

namespace Postling
{

namespace
{
// Longest time between two looks at the servers.
constexpr int IntervalS = 15 * 60;
// Time kept of a run's budget for logging out and writing.
constexpr int MarginMs = 1500;
#ifdef TUXLING
// The answer to lull is sent this long before the budget ends.
constexpr int AnswerMs = 400;
#endif
}

Service::Service(Store &store, Accounts &accounts, Engine &engine, QObject *parent)
    : QObject(parent)
    , m_store(store)
    , m_accounts(accounts)
    , m_engine(engine)
{
    connect(&m_engine, &Engine::foldersChanged, this, &Service::FoldersChanged);
    connect(&m_engine, &Engine::folderChanged, this, &Service::FolderChanged);
    connect(&m_engine, &Engine::syncingChanged, this, &Service::SyncingChanged);
    connect(&m_engine, &Engine::accountStateChanged, this, &Service::AccountsChanged);
    connect(&m_engine, &Engine::bodyFetched, this, &Service::BodyFetched);
    connect(&m_engine, &Engine::partFetched, this, &Service::PartFetched);
    connect(&m_engine, &Engine::sent, this, &Service::Sent);
    connect(&m_engine, &Engine::searchDone, this, &Service::SearchDone);
    qDBusRegisterMetaType<QList<qlonglong>>();
    connect(&m_accounts, &Accounts::accountAdded, this, &Service::AccountsChanged);
    connect(&m_accounts, &Accounts::accountRemoved, this, &Service::AccountsChanged);
    connect(&m_accounts, &Accounts::accountChanged, this, &Service::AccountsChanged);

#ifdef TUXLING
    Lull::Options options;
    options.intervalS = IntervalS;
    options.network = Lull::Options::Network::Required;
    options.largeOnly = true;
    options.workMs = 4000;
    options.name = QStringLiteral("mail");
    m_lull = new Lull::Client(options, this);
    connect(m_lull, &Lull::Client::run, this, &Service::windowRun);
    connect(&m_engine, &Engine::idle, this, &Service::windowDone);
    m_limit = new QTimer(this);
    m_limit->setSingleShot(true);
    m_limit->setTimerType(Qt::PreciseTimer);
    connect(m_limit, &QTimer::timeout, this, [this] {
        // With the display on the work may go on, only lull does not wait
        // for it.
        if (!m_run.awake) {
            m_engine.abort();
        }
        windowDone();
    });
#else
    m_timer = new QTimer(this);
    m_timer->setInterval(IntervalS * 1000);
    connect(m_timer, &QTimer::timeout, this, [this] {
        m_engine.syncAll(Engine::Why::Background);
    });
    m_timer->start();
#endif
}

bool Service::start()
{
    QDBusConnection bus = QDBusConnection::sessionBus();
    if (!bus.registerObject(QString::fromLatin1(ObjectPath), this, QDBusConnection::ExportScriptableContents)) {
        qCWarning(POSTLINGD) << "cannot register the object";
        return false;
    }
    if (!bus.registerService(QString::fromLatin1(ServiceName))) {
        qCWarning(POSTLINGD) << "the name" << ServiceName << "is taken";
        return false;
    }
    // The accounts are listed asynchronously; look at the servers once the
    // list had time to arrive.
    QTimer::singleShot(3000, this, [this] {
        m_engine.syncAll(Engine::Why::Background);
    });
    return true;
}

#ifdef TUXLING
void Service::windowRun(const Lull::Run &run)
{
    // A run of the client's own timer knows nothing about the network.
    if (!run.fallback && run.network == 0) {
        m_engine.missed();
        m_lull->done(run);
        return;
    }
    const bool dark = !run.awake && !run.fallback;
    if (m_engine.busy() && !(dark && (m_inRun || m_engine.interrupted()))) {
        // Somebody looks already, or the user started something before the
        // display went off; that work goes on and does not need the window.
        if (dark) {
            m_engine.missed();
        }
        m_lull->done(run);
        return;
    }
    // If the last run is still there, lull has given it up: the system went
    // to sleep in the middle of it. This one takes its place.
    m_run = run;
    m_inRun = true;
    if (run.budgetMs) {
        m_limit->start(qMax(500, int(run.budgetMs) - AnswerMs));
    } else {
        m_limit->stop();
    }
    const qint64 deadline = run.budgetMs ? QDateTime::currentMSecsSinceEpoch() + qMax<qint64>(1000, qint64(run.budgetMs) - MarginMs) : 0;
    if (dark) {
        m_engine.syncDark(deadline);
    } else {
        m_engine.syncAll(Engine::Why::Background, deadline);
    }
}

void Service::windowDone()
{
    if (m_inRun) {
        m_inRun = false;
        m_limit->stop();
        m_lull->done(m_run);
    }
}
#endif

void Service::Sync()
{
    m_engine.syncAll(Engine::Why::User);
}

void Service::Check()
{
    m_engine.syncAll(Engine::Why::Background);
}

void Service::SyncFolder(qlonglong folder)
{
    m_engine.syncFolder(folder);
}

void Service::SetFolderSync(qlonglong folder, bool sync)
{
    const Store::Folder f = m_store.folder(folder);
    if (!f.id || !m_store.setFolderSync(folder, sync)) {
        return;
    }
    Q_EMIT FoldersChanged(f.account);
    if (sync) {
        m_engine.syncFolder(folder);
    }
}

bool Service::IsSyncing(qlonglong account)
{
    return m_engine.isSyncing(account);
}

void Service::SetFlags(const QList<qlonglong> &messages, int set, int clear)
{
    m_engine.setFlags(messages, set & 0xffff, clear & 0xffff);
}

void Service::Move(const QList<qlonglong> &messages, qlonglong folder)
{
    m_engine.move(messages, folder);
}

bool Service::MoveToRole(const QList<qlonglong> &messages, int role)
{
    return m_engine.moveToRole(messages, FolderRole(role));
}

void Service::Delete(const QList<qlonglong> &messages)
{
    m_engine.remove(messages);
}

qlonglong Service::SaveDraft(const QVariantMap &draft)
{
    return m_engine.saveDraft(draft);
}

qlonglong Service::SendMessage(const QVariantMap &draft)
{
    return m_engine.send(draft);
}

void Service::SearchServer(qlonglong folder, const QString &text)
{
    m_engine.searchServer(folder, text);
}

void Service::FetchBody(qlonglong message)
{
    m_engine.fetchBody(message);
}

void Service::FetchPart(qlonglong message, const QString &partId)
{
    m_engine.fetchPart(message, partId);
}

bool Service::RequestAccount(const QString &parentWindow)
{
    return m_accounts.requestAccount(parentWindow);
}

}

#include "moc_service.cpp"
