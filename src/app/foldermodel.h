// SPDX-FileCopyrightText: 2026 masterxq
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <QAbstractListModel>
#include <qqmlregistration.h>

namespace Postling
{

/*
 * What the drawer lists: the unified inbox (with more than one account),
 * then per account a heading and its folders, special folders first.
 */
class FolderModel : public QAbstractListModel
{
    Q_OBJECT
    QML_ELEMENT

public:
    enum Kind {
        Unified,
        Account,
        Folder,
    };
    Q_ENUM(Kind)

    enum Roles {
        KindRole = Qt::UserRole + 1,
        FolderIdRole, // row of the folder, 0 for the unified inbox
        AccountIdRole,
        NameRole, // as shown
        IconRole,
        UnreadRole,
        DepthRole,
        FolderRoleRole,
        SyncingRole,
        ErrorRole, // of an account: what is wrong with it, empty if nothing
    };

    explicit FolderModel(QObject *parent = nullptr);

    int rowCount(const QModelIndex &parent = {}) const override;
    QVariant data(const QModelIndex &index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;

    // Name of a folder for the title of the list; "" if it is gone.
    Q_INVOKABLE QString folderName(qint64 folder) const;
    // Address of the account of a folder.
    Q_INVOKABLE QString folderAccount(qint64 folder) const;
    // The folder to show first: the inbox of the first account, 0 if none.
    Q_INVOKABLE qint64 firstInbox() const;

private:
    struct Row {
        Kind kind = Folder;
        qint64 folder = 0;
        qint64 account = 0;
        QString name;
        QString icon;
        int unread = 0;
        int depth = 0;
        int role = 0;
        QString error;
    };
    void reload();

    QList<Row> m_rows;
};

}
