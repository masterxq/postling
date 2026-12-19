// SPDX-FileCopyrightText: 2026 masterxq
// SPDX-License-Identifier: GPL-3.0-or-later

#include "backend.h"
#include "schema.h"

#include <QDBusConnection>
#include <QDBusConnectionInterface>
#include <QDBusMessage>
#include <QDBusMetaType>
#include <QDBusPendingCallWatcher>
#include <QDBusServiceWatcher>
#include <QCoreApplication>
#include <KFormat>

#include <QDirIterator>
#include <QFileInfo>
#include <QProcess>
#include <QStandardPaths>
#include <QJSEngine>

namespace Postling
{

static Backend *s_instance = nullptr;

namespace
{
QVariant rows(const QVariantList &messages)
{
    QList<qlonglong> list;
    list.reserve(messages.size());
    for (const QVariant &m : messages) {
        list.append(m.toLongLong());
    }
    return QVariant::fromValue(list);
}
}

Backend::Backend(QObject *parent)
    : QObject(parent)
{
    QDBusConnection bus = QDBusConnection::sessionBus();
    const QString service = QString::fromLatin1(ServiceName);
    const QString path = QString::fromLatin1(ObjectPath);
    const QString interface = QString::fromLatin1(Interface);
    bus.connect(service, path, interface, QStringLiteral("AccountsChanged"), this, SLOT(onAccountsChanged()));
    bus.connect(service, path, interface, QStringLiteral("FoldersChanged"), this, SLOT(onFoldersChanged(qlonglong)));
    bus.connect(service, path, interface, QStringLiteral("FolderChanged"), this, SLOT(onFolderChanged(qlonglong)));
    bus.connect(service, path, interface, QStringLiteral("SyncingChanged"), this, SLOT(onSyncingChanged(qlonglong, bool)));
    qDBusRegisterMetaType<QList<qlonglong>>();
    bus.connect(service, path, interface, QStringLiteral("BodyFetched"), this, SLOT(onBodyFetched(qlonglong, bool)));
    bus.connect(service, path, interface, QStringLiteral("SearchDone"), this, SLOT(onSearchDone(qlonglong, QString, QList<qlonglong>)));
    bus.connect(service, path, interface, QStringLiteral("PartFetched"), this, SLOT(onPartFetched(qlonglong, QString, QString)));
    qDBusRegisterMetaType<QList<qlonglong>>();

    auto *watcher = new QDBusServiceWatcher(service, bus, QDBusServiceWatcher::WatchForOwnerChange, this);
    connect(watcher, &QDBusServiceWatcher::serviceOwnerChanged, this, [this](const QString &, const QString &, const QString &owner) {
        m_available = !owner.isEmpty();
        if (!m_available && !m_syncing.isEmpty()) {
            m_syncing.clear();
            Q_EMIT syncingChanged();
        }
        Q_EMIT availableChanged();
        Q_EMIT accountsChanged();
    });
    m_available = bus.interface() && bus.interface()->isServiceRegistered(service);
    if (!m_available) {
        // Starts the service; it creates the database.
        call(QStringLiteral("IsSyncing"), {qlonglong(0)});
    }
}

Backend *Backend::instance()
{
    if (!s_instance) {
        s_instance = new Backend(QCoreApplication::instance());
    }
    return s_instance;
}

Backend *Backend::create(QQmlEngine *, QJSEngine *)
{
    Backend *backend = instance();
    QJSEngine::setObjectOwnership(backend, QJSEngine::CppOwnership);
    return backend;
}

Database *Backend::database()
{
    if (!m_db.isOpen()) {
        const QString path = databasePath();
        if (!QFileInfo::exists(path) || !m_db.open(path, Database::Mode::Read)) {
            return nullptr;
        }
        Schema::configureReader(m_db);
        if (Schema::version(m_db) != SchemaVersion) {
            m_db.close();
            return nullptr;
        }
    }
    return &m_db;
}

int Backend::accountCount()
{
    Database *db = database();
    if (!db) {
        return 0;
    }
    Statement q(*db, "SELECT COUNT(*) FROM account");
    return q.step() == Statement::Row ? int(q.int64(0)) : 0;
}

QVariantList Backend::accounts()
{
    QVariantList list;
    if (Database *db = database()) {
        Statement q(*db, "SELECT id, email, koa_id, state, error FROM account ORDER BY position, id");
        while (q.step() == Statement::Row) {
            list.append(QVariantMap{{QStringLiteral("id"), q.int64(0)},
                                    {QStringLiteral("email"), q.text(1)},
                                    {QStringLiteral("koaId"), q.text(2)},
                                    {QStringLiteral("error"), q.int64(3) ? q.text(4) : QString()}});
        }
    }
    return list;
}

QString Backend::storageText()
{
    qint64 bytes = QFileInfo(databasePath()).size();
    QDirIterator it(partsPath(), QDir::Files, QDirIterator::Subdirectories);
    while (it.hasNext()) {
        it.next();
        bytes += it.fileInfo().size();
    }
    return KFormat().formatByteSize(double(bytes), 0);
}

QVariantList Backend::foldersOf(qint64 account)
{
    QVariantList list;
    if (Database *db = database()) {
        Statement q(*db, "SELECT id, path, sync, notify, delimiter FROM folder WHERE account = ? AND selectable = 1 AND role != 7 ORDER BY role = 0, role, path");
        q.bind(1, account);
        while (q.step() == Statement::Row) {
            QString name = q.text(1);
            if (!q.text(4).isEmpty()) {
                name.replace(q.text(4), QStringLiteral(" / "));
            }
            list.append(QVariantMap{{QStringLiteral("id"), q.int64(0)},
                                    {QStringLiteral("name"), name},
                                    {QStringLiteral("sync"), q.int64(2) != 0},
                                    {QStringLiteral("notify"), q.int64(3) != 0}});
        }
    }
    return list;
}

void Backend::setFolderSync(qint64 folder, bool sync)
{
    call(QStringLiteral("SetFolderSync"), {qlonglong(folder), sync});
}

void Backend::openAccountSettings()
{
    // Opens the page in the settings of the system (on a phone there is no
    // window for a single page).
    const QString module = QStringLiteral("kcm_konlineaccounts");
    for (const QString &program : {QStringLiteral("plasma-open-settings"), QStringLiteral("kcmshell6")}) {
        if (!QStandardPaths::findExecutable(program).isEmpty() && QProcess::startDetached(program, {module})) {
            return;
        }
    }
}

void Backend::call(const QString &method, const QVariantList &arguments)
{
    QDBusMessage m =
        QDBusMessage::createMethodCall(QString::fromLatin1(ServiceName), QString::fromLatin1(ObjectPath), QString::fromLatin1(Interface), method);
    m.setArguments(arguments);
    QDBusConnection::sessionBus().asyncCall(m);
}

void Backend::sync()
{
    call(QStringLiteral("Sync"));
}

void Backend::check()
{
    call(QStringLiteral("Check"));
}

void Backend::requestAccount()
{
    call(QStringLiteral("RequestAccount"), {QString()});
}

void Backend::syncFolder(qint64 folder)
{
    if (folder > 0) {
        call(QStringLiteral("SyncFolder"), {qlonglong(folder)});
    }
}

void Backend::markRead(const QVariantList &messages, bool read)
{
    call(QStringLiteral("SetFlags"), {rows(messages), read ? int(Seen) : 0, read ? 0 : int(Seen)});
}

void Backend::setStarred(const QVariantList &messages, bool starred)
{
    call(QStringLiteral("SetFlags"), {rows(messages), starred ? int(Flagged) : 0, starred ? 0 : int(Flagged)});
}

void Backend::remove(const QVariantList &messages)
{
    call(QStringLiteral("Delete"), {rows(messages)});
}

void Backend::moveTo(const QVariantList &messages, qint64 folder)
{
    call(QStringLiteral("Move"), {rows(messages), qlonglong(folder)});
}

void Backend::moveToRole(const QVariantList &messages, int role)
{
    call(QStringLiteral("MoveToRole"), {rows(messages), role});
}

void Backend::archive(const QVariantList &messages)
{
    moveToRole(messages, int(FolderRole::Archive));
}

void Backend::spam(const QVariantList &messages)
{
    moveToRole(messages, int(FolderRole::Spam));
}

void Backend::notSpam(const QVariantList &messages)
{
    moveToRole(messages, int(FolderRole::Inbox));
}

void Backend::searchServer(qint64 folder, const QString &text)
{
    call(QStringLiteral("SearchServer"), {qlonglong(folder), text});
}

void Backend::onSearchDone(qlonglong folder, const QString &text, const QList<qlonglong> &rows)
{
    QVariantList list;
    for (qlonglong row : rows) {
        list.append(row);
    }
    Q_EMIT searchDone(folder, text, list);
}

void Backend::fetchBody(qint64 message)
{
    call(QStringLiteral("FetchBody"), {qlonglong(message)});
}

void Backend::fetchPart(qint64 message, const QString &partId)
{
    call(QStringLiteral("FetchPart"), {qlonglong(message), partId});
}

int Backend::folderRole(qint64 folder)
{
    Database *db = database();
    if (!db) {
        return 0;
    }
    Statement q(*db, "SELECT role FROM folder WHERE id = ?");
    q.bind(1, folder);
    return q.step() == Statement::Row ? int(q.int64(0)) : 0;
}

int Backend::messageFolderRole(qint64 message)
{
    Database *db = database();
    if (!db) {
        return 0;
    }
    Statement q(*db, "SELECT f.role FROM message m JOIN folder f ON f.id = m.folder WHERE m.id = ?");
    q.bind(1, message);
    return q.step() == Statement::Row ? int(q.int64(0)) : 0;
}

bool Backend::hasFolder(qint64 folder, int role)
{
    Database *db = database();
    if (!db) {
        return false;
    }
    Statement q(*db, "SELECT 1 FROM folder o JOIN folder f ON f.account = o.account WHERE o.id = ?1 AND f.role = ?2 AND f.id != ?1 AND f.selectable = 1");
    q.bind(1, folder).bind(2, qint64(role));
    return q.step() == Statement::Row;
}

qint64 Backend::folderAccount(qint64 folder)
{
    Database *db = database();
    if (!db) {
        return 0;
    }
    Statement q(*db, "SELECT account FROM folder WHERE id = ?");
    q.bind(1, folder);
    return q.step() == Statement::Row ? q.int64(0) : 0;
}

void Backend::onBodyFetched(qlonglong message, bool ok)
{
    Q_EMIT bodyFetched(message, ok);
}

void Backend::onPartFetched(qlonglong message, const QString &partId, const QString &file)
{
    Q_EMIT partFetched(message, partId, file);
}

void Backend::onAccountsChanged()
{
    Q_EMIT accountsChanged();
}

void Backend::onFoldersChanged(qlonglong account)
{
    Q_EMIT foldersChanged(account);
}

void Backend::onFolderChanged(qlonglong folder)
{
    Q_EMIT folderChanged(folder);
}

void Backend::onSyncingChanged(qlonglong account, bool syncing)
{
    const bool before = !m_syncing.isEmpty();
    if (syncing) {
        m_syncing.insert(account);
    } else {
        m_syncing.remove(account);
    }
    if (before != !m_syncing.isEmpty()) {
        Q_EMIT syncingChanged();
    }
    // Not accountsChanged: that reloads every list and the folders.
    Q_EMIT accountSyncingChanged(account);
}

}

#include "moc_backend.cpp"
