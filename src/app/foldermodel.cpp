// SPDX-FileCopyrightText: 2026 masterxq
// SPDX-License-Identifier: GPL-3.0-or-later

#include "foldermodel.h"
#include "backend.h"
#include "schema.h"

#include <KLocalizedString>

namespace Postling
{

namespace
{

QString roleName(FolderRole role, const QString &name)
{
    switch (role) {
    case FolderRole::Inbox:
        return i18nc("@item mail folder", "Inbox");
    case FolderRole::Drafts:
        return i18nc("@item mail folder", "Drafts");
    case FolderRole::Sent:
        return i18nc("@item mail folder", "Sent");
    case FolderRole::Archive:
        return i18nc("@item mail folder", "Archive");
    case FolderRole::Spam:
        return i18nc("@item mail folder", "Spam");
    case FolderRole::Trash:
        return i18nc("@item mail folder", "Trash");
    case FolderRole::Outbox:
        return i18nc("@item mail folder", "Outbox");
    case FolderRole::None:
        break;
    }
    return name;
}

QString roleIcon(FolderRole role)
{
    switch (role) {
    case FolderRole::Inbox:
        return QStringLiteral("mail-folder-inbox");
    case FolderRole::Drafts:
        return QStringLiteral("document-edit");
    case FolderRole::Sent:
        return QStringLiteral("mail-folder-sent");
    case FolderRole::Archive:
        return QStringLiteral("archive-insert");
    case FolderRole::Spam:
        return QStringLiteral("mail-mark-junk");
    case FolderRole::Trash:
        return QStringLiteral("user-trash");
    case FolderRole::Outbox:
        return QStringLiteral("mail-folder-outbox");
    case FolderRole::None:
        break;
    }
    return QStringLiteral("folder");
}

QString stateText(AccountState state)
{
    switch (state) {
    case AccountState::Ok:
        return {};
    case AccountState::AccessDenied:
        return i18nc("@info account state", "Not allowed to use this account");
    case AccountState::LoginFailed:
        return i18nc("@info account state", "Sign-in failed");
    case AccountState::Unreachable:
        return i18nc("@info account state", "Server not reachable");
    case AccountState::Failed:
        return i18nc("@info account state", "Synchronisation failed");
    }
    return {};
}

}

FolderModel::FolderModel(QObject *parent)
    : QAbstractListModel(parent)
{
    Backend *backend = Backend::instance();
    connect(backend, &Backend::accountsChanged, this, &FolderModel::reload);
    connect(backend, &Backend::foldersChanged, this, &FolderModel::reload);
    connect(backend, &Backend::folderChanged, this, &FolderModel::reload);
    connect(backend, &Backend::accountSyncingChanged, this, [this](qint64 account) {
        for (int i = 0; i < m_rows.size(); ++i) {
            if (m_rows.at(i).kind == Account && m_rows.at(i).account == account) {
                Q_EMIT dataChanged(index(i), index(i), {SyncingRole});
            }
        }
    });
    reload();
}

void FolderModel::reload()
{
    QList<Row> rows;
    Database *db = Backend::instance()->database();
    if (db) {
        struct Acc {
            qint64 id;
            QString email;
            AccountState state;
        };
        QList<Acc> accounts;
        Statement a(*db, "SELECT id, email, state FROM account ORDER BY position, id");
        while (a.step() == Statement::Row) {
            accounts.append({a.int64(0), a.text(1), AccountState(a.int64(2))});
        }
        if (accounts.size() > 1) {
            Row unified;
            unified.kind = Unified;
            unified.name = i18nc("@item the inboxes of all accounts together", "All inboxes");
            unified.icon = QStringLiteral("mail-folder-inbox");
            Statement u(*db, "SELECT COALESCE(SUM(unread), 0) FROM folder WHERE role = 1");
            if (u.step() == Statement::Row) {
                unified.unread = int(u.int64(0));
            }
            rows.append(unified);
        }
        for (const Acc &acc : std::as_const(accounts)) {
            Row head;
            head.kind = Account;
            head.account = acc.id;
            head.name = acc.email;
            head.error = stateText(acc.state);
            rows.append(head);
            Statement f(*db,
                        "SELECT id, path, name, delimiter, role, unread FROM folder WHERE account = ? AND subscribed = 1"
                        " ORDER BY role = 0, role, path COLLATE NOCASE");
            f.bind(1, acc.id);
            while (f.step() == Statement::Row) {
                Row r;
                r.kind = Folder;
                r.folder = f.int64(0);
                r.account = acc.id;
                r.role = int(f.int64(4));
                r.name = roleName(FolderRole(r.role), f.text(2));
                r.icon = roleIcon(FolderRole(r.role));
                r.unread = int(f.int64(5));
                const QString delimiter = f.text(3);
                r.depth = r.role == 0 && !delimiter.isEmpty() ? int(f.text(1).count(delimiter)) : 0;
                rows.append(r);
            }
        }
    }
    // The same folders as before (the usual case after a synchronisation):
    // only the rows whose numbers or names changed, so that the views keep
    // their items.
    bool same = rows.size() == m_rows.size();
    for (int i = 0; same && i < rows.size(); ++i) {
        same = rows.at(i).kind == m_rows.at(i).kind && rows.at(i).folder == m_rows.at(i).folder && rows.at(i).account == m_rows.at(i).account;
    }
    if (same) {
        for (int i = 0; i < rows.size(); ++i) {
            const Row &a = rows.at(i);
            const Row &b = m_rows.at(i);
            if (a.name != b.name || a.icon != b.icon || a.unread != b.unread || a.depth != b.depth || a.role != b.role || a.error != b.error) {
                m_rows[i] = a;
                Q_EMIT dataChanged(index(i), index(i));
            }
        }
        return;
    }
    beginResetModel();
    m_rows = rows;
    endResetModel();
}

int FolderModel::rowCount(const QModelIndex &parent) const
{
    return parent.isValid() ? 0 : int(m_rows.size());
}

QVariant FolderModel::data(const QModelIndex &index, int role) const
{
    if (index.row() < 0 || index.row() >= m_rows.size()) {
        return {};
    }
    const Row &r = m_rows.at(index.row());
    switch (role) {
    case KindRole:
        return r.kind;
    case FolderIdRole:
        return r.folder;
    case AccountIdRole:
        return r.account;
    case NameRole:
        return r.name;
    case IconRole:
        return r.icon;
    case UnreadRole:
        return r.unread;
    case DepthRole:
        return r.depth;
    case FolderRoleRole:
        return r.role;
    case SyncingRole:
        return Backend::instance()->isSyncing(r.account);
    case ErrorRole:
        return r.error;
    }
    return {};
}

QHash<int, QByteArray> FolderModel::roleNames() const
{
    return {{KindRole, "kind"},
            {FolderIdRole, "folderId"},
            {AccountIdRole, "accountId"},
            {NameRole, "name"},
            {IconRole, "iconName"},
            {UnreadRole, "unread"},
            {DepthRole, "depth"},
            {FolderRoleRole, "folderRole"},
            {SyncingRole, "syncing"},
            {ErrorRole, "error"}};
}

QString FolderModel::folderName(qint64 folder) const
{
    for (const Row &r : m_rows) {
        if (r.kind != Account && r.folder == folder) {
            return r.name;
        }
    }
    return {};
}

QString FolderModel::folderAccount(qint64 folder) const
{
    qint64 account = 0;
    for (const Row &r : m_rows) {
        if (r.kind == Folder && r.folder == folder) {
            account = r.account;
        }
    }
    for (const Row &r : m_rows) {
        if (r.kind == Account && r.account == account) {
            return r.name;
        }
    }
    return {};
}

qint64 FolderModel::firstInbox() const
{
    for (const Row &r : m_rows) {
        if (r.kind == Folder && r.role == int(FolderRole::Inbox)) {
            return r.folder;
        }
    }
    return 0;
}

}

#include "moc_foldermodel.cpp"
