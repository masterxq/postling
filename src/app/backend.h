// SPDX-FileCopyrightText: 2026 masterxq
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "sqlite.h"

#include <QObject>
#include <QSet>
#include <QVariantList>
#include <qqmlregistration.h>

class QJSEngine;
class QQmlEngine;

namespace Postling
{

/*
 * The application's side of the service: reads the database (read-only) and
 * hears what changed in it. One per application, a QML singleton.
 */
class Backend : public QObject
{
    Q_OBJECT
    QML_ELEMENT
    QML_SINGLETON
    // The service answers on the bus.
    Q_PROPERTY(bool available READ available NOTIFY availableChanged)
    // An account is being synchronised.
    Q_PROPERTY(bool syncing READ syncing NOTIFY syncingChanged)
    Q_PROPERTY(int accountCount READ accountCount NOTIFY accountsChanged)
    // id, email, koaId, error
    Q_PROPERTY(QVariantList accounts READ accounts NOTIFY accountsChanged)
    // How much the texts and attachments on the device take, as text.
    Q_PROPERTY(QString storageText READ storageText NOTIFY accountsChanged)

public:
    // The one instance; QML gets the same.
    static Backend *instance();
    static Backend *create(QQmlEngine *, QJSEngine *);

    // The reader; null when there is no database yet.
    Database *database();
    bool available() const
    {
        return m_available;
    }
    bool syncing() const
    {
        return !m_syncing.isEmpty();
    }
    bool isSyncing(qint64 account) const
    {
        return m_syncing.contains(account);
    }
    int accountCount();
    QVariantList accounts();
    QString storageText();
    // id, name, sync, notify of the folders of an account that can hold mail
    Q_INVOKABLE QVariantList foldersOf(qint64 account);
    Q_INVOKABLE void setFolderSync(qint64 folder, bool sync);
    // Opens the system's settings for online accounts.
    Q_INVOKABLE void openAccountSettings();

    // Looks at the servers now.
    Q_INVOKABLE void sync();
    // Looks for new mail only, as the service does in the background.
    Q_INVOKABLE void check();
    // Opens the system's dialog for a new mail account.
    Q_INVOKABLE void requestAccount();
    // The user opened a folder: looks at it, also if it is one that is not
    // fetched in the background.
    Q_INVOKABLE void syncFolder(qint64 folder);

    // What is done with messages (lists of rows of the table message). The
    // service changes the database at once and tells the server later.
    Q_INVOKABLE void markRead(const QVariantList &messages, bool read);
    Q_INVOKABLE void setStarred(const QVariantList &messages, bool starred);
    Q_INVOKABLE void remove(const QVariantList &messages);
    Q_INVOKABLE void moveTo(const QVariantList &messages, qint64 folder);
    Q_INVOKABLE void archive(const QVariantList &messages);
    Q_INVOKABLE void spam(const QVariantList &messages);
    // Out of the spam folder, back to the inbox.
    Q_INVOKABLE void notSpam(const QVariantList &messages);
    // Asks the server which messages hold the words (folder 0: all folders
    // fetched in the background). Answered by searchDone per folder.
    Q_INVOKABLE void searchServer(qint64 folder, const QString &text);
    Q_INVOKABLE void fetchBody(qint64 message);
    Q_INVOKABLE void fetchPart(qint64 message, const QString &partId);

    // FolderRole of a folder, and whether its account has another folder
    // with a role (archive, spam, trash).
    Q_INVOKABLE int folderRole(qint64 folder);
    Q_INVOKABLE int messageFolderRole(qint64 message);
    Q_INVOKABLE bool hasFolder(qint64 folder, int role);
    Q_INVOKABLE qint64 folderAccount(qint64 folder);

Q_SIGNALS:
    void availableChanged();
    void syncingChanged();
    // The synchronisation of one account began or ended.
    void accountSyncingChanged(qint64 account);
    void accountsChanged();
    void foldersChanged(qint64 account);
    void folderChanged(qint64 folder);
    void bodyFetched(qint64 message, bool ok);
    void searchDone(qint64 folder, const QString &text, const QVariantList &rows);
    // file is empty when the part could not be fetched.
    void partFetched(qint64 message, const QString &partId, const QString &file);

private Q_SLOTS:
    void onAccountsChanged();
    void onFoldersChanged(qlonglong account);
    void onFolderChanged(qlonglong folder);
    void onSyncingChanged(qlonglong account, bool syncing);
    void onBodyFetched(qlonglong message, bool ok);
    void onSearchDone(qlonglong folder, const QString &text, const QList<qlonglong> &rows);
    void onPartFetched(qlonglong message, const QString &partId, const QString &file);

private:
    explicit Backend(QObject *parent = nullptr);
    void call(const QString &method, const QVariantList &arguments = {});
    void moveToRole(const QVariantList &messages, int role);

    Database m_db;
    bool m_available = false;
    QSet<qint64> m_syncing;
};

}
