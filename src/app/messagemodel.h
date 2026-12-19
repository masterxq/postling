// SPDX-FileCopyrightText: 2026 masterxq
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <QAbstractListModel>
#include <QSet>
#include <QDateTime>
#include <qqmlregistration.h>

namespace Postling
{

/*
 * The message list of one folder, or of all inboxes (folder 0), newest
 * first, optionally narrowed by a search text. Rows are read in pages as the
 * view scrolls; a change in the database is merged into the rows shown, so
 * that the view keeps its place.
 */
class MessageModel : public QAbstractListModel
{
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(qint64 folder READ folder WRITE setFolder NOTIFY folderChanged)
    Q_PROPERTY(QString search READ search WRITE setSearch NOTIFY searchChanged)
    // The search looks into every folder, not only the one shown.
    Q_PROPERTY(bool searchEverywhere READ searchEverywhere WRITE setSearchEverywhere NOTIFY searchEverywhereChanged)
    // Only what is not read yet.
    Q_PROPERTY(bool unreadOnly READ unreadOnly WRITE setUnreadOnly NOTIFY unreadOnlyChanged)
    // Conversations of the folder as one row each (not in a search).
    Q_PROPERTY(bool threaded READ threaded WRITE setThreaded NOTIFY threadedChanged)
    // Not 0: the messages of this conversation, from every folder but
    // trash and spam; folder is not used then.
    Q_PROPERTY(qint64 thread READ thread WRITE setThread NOTIFY threadChanged)
    Q_PROPERTY(Sort sort READ sort WRITE setSort NOTIFY sortChanged)
    Q_PROPERTY(bool ascending READ ascending WRITE setAscending NOTIFY sortChanged)
    Q_PROPERTY(int count READ count NOTIFY countChanged)
    Q_PROPERTY(int selectedCount READ selectedCount NOTIFY selectionChanged)
    // The server is being asked for more results of the search.
    Q_PROPERTY(bool searchingServer READ searchingServer NOTIFY searchingServerChanged)
    // The server was asked for this search text already.
    Q_PROPERTY(bool serverAsked READ serverAsked NOTIFY searchingServerChanged)

public:
    enum Sort {
        ByDate,
        BySubject,
        BySender,
        ByUnread,
        ByStarred,
        ByAttachments,
    };
    Q_ENUM(Sort)

    enum Roles {
        MessageIdRole = Qt::UserRole + 1,
        SubjectRole,
        SenderRole, // name, or the address if there is none
        SenderAddressRole,
        PreviewRole,
        DateTextRole,
        UnreadRole,
        StarredRole,
        AnsweredRole,
        ForwardedRole,
        AttachmentsRole,
        FolderIdRole,
        FolderNameRole,
        ThreadRole,
        // Messages of the conversation in this folder; 1 if not threaded.
        ThreadCountRole,
        SelectedRole,
    };

    explicit MessageModel(QObject *parent = nullptr);

    int rowCount(const QModelIndex &parent = {}) const override;
    QVariant data(const QModelIndex &index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;
    bool canFetchMore(const QModelIndex &parent) const override;
    void fetchMore(const QModelIndex &parent) override;

    qint64 folder() const
    {
        return m_folder;
    }
    void setFolder(qint64 folder);
    QString search() const
    {
        return m_search;
    }
    void setSearch(const QString &search);
    bool searchEverywhere() const
    {
        return m_everywhere;
    }
    void setSearchEverywhere(bool everywhere);
    bool unreadOnly() const
    {
        return m_unreadOnly;
    }
    void setUnreadOnly(bool unreadOnly);
    bool threaded() const
    {
        return m_threaded;
    }
    void setThreaded(bool threaded);
    qint64 thread() const
    {
        return m_thread;
    }
    void setThread(qint64 thread);
    Sort sort() const
    {
        return m_sort;
    }
    void setSort(Sort sort);
    bool ascending() const
    {
        return m_ascending;
    }
    void setAscending(bool ascending);
    int count() const
    {
        return int(m_rows.size());
    }
    int selectedCount() const
    {
        return int(m_selected.size());
    }

    // The messages a row stands for: the message, or all of its
    // conversation in the folder.
    Q_INVOKABLE QVariantList messagesOf(qint64 messageId) const;
    Q_INVOKABLE void toggleSelected(qint64 messageId);
    Q_INVOKABLE void selectAll();
    Q_INVOKABLE void clearSelection();
    // The messages of the selected rows.
    Q_INVOKABLE QVariantList selectedMessages() const;
    // Whether every selected row is read / starred.
    Q_INVOKABLE bool selectionRead() const;
    Q_INVOKABLE bool selectionStarred() const;
    // The row after (or before) a message, 0 at the end: for paging through
    // messages on the reading page.
    Q_INVOKABLE qint64 neighbour(qint64 messageId, int step) const;
    // Asks the server for messages with the search text whose text is not
    // on the device; they join the results.
    Q_INVOKABLE void searchServer();
    bool searchingServer() const
    {
        return m_serverPending > 0;
    }
    bool serverAsked() const
    {
        return m_serverAsked;
    }

    // How a date is shown in lists: the time for today, the weekday within
    // a week, else the date.
    static QString dateText(qint64 secs, const QDateTime &now);

Q_SIGNALS:
    void folderChanged();
    void searchChanged();
    void searchEverywhereChanged();
    void unreadOnlyChanged();
    void countChanged();
    void threadedChanged();
    void threadChanged();
    void sortChanged();
    void selectionChanged();
    void searchingServerChanged();

private:
    struct Row {
        qint64 id = 0;
        qint64 date = 0;
        QString subject;
        QString senderName;
        QString senderAddress;
        QString preview;
        int flags = 0;
        int attachments = 0;
        qint64 folder = 0;
        QString folderName;
        qint64 thread = 0;
        int threadCount = 1;
        bool operator==(const Row &) const = default;
    };
    // after: the last row shown, for the next page (sorted by date only).
    QList<Row> query(int limit, int offset, const Row *after = nullptr) const;
    bool grouped() const;
    void reset();
    void refresh(qint64 folder);

    qint64 m_folder = -1;
    QString m_search;
    bool m_everywhere = false;
    bool m_unreadOnly = false;
    QList<Row> m_rows;
    bool m_more = false;
    bool m_threaded = false;
    qint64 m_thread = 0;
    Sort m_sort = ByDate;
    bool m_ascending = false;
    QSet<qint64> m_selected;
    // Rows the server found for the search text
    QSet<qint64> m_serverRows;
    int m_serverPending = 0;
    bool m_serverAsked = false;
};

}
