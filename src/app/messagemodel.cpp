// SPDX-FileCopyrightText: 2026 masterxq
// SPDX-License-Identifier: GPL-3.0-or-later

#include "messagemodel.h"
#include "backend.h"
#include "schema.h"

#include <KLocalizedString>

#include <QLocale>

namespace Postling
{

namespace
{
constexpr int Page = 100;

// The words of the user as an FTS5 query: every word must begin a word of
// the message.
QString ftsQuery(const QString &text)
{
    QStringList terms;
    const QStringList words = text.split(QLatin1Char(' '), Qt::SkipEmptyParts);
    for (QString word : words) {
        word.replace(QLatin1Char('"'), QLatin1String("\"\""));
        terms.append(QLatin1Char('"') + word + QLatin1String("\"*"));
    }
    return terms.join(QLatin1Char(' '));
}
}

MessageModel::MessageModel(QObject *parent)
    : QAbstractListModel(parent)
{
    connect(Backend::instance(), &Backend::folderChanged, this, &MessageModel::refresh);
    connect(Backend::instance(), &Backend::accountsChanged, this, [this] {
        refresh(0);
    });
    connect(Backend::instance(), &Backend::searchDone, this, [this](qint64, const QString &text, const QVariantList &rows) {
        if (m_serverPending <= 0 || text != m_search.trimmed()) {
            return;
        }
        --m_serverPending;
        for (const QVariant &row : rows) {
            m_serverRows.insert(row.toLongLong());
        }
        Q_EMIT searchingServerChanged();
        if (!rows.isEmpty()) {
            refresh(0);
        }
    });
}

QString MessageModel::dateText(qint64 secs, const QDateTime &now)
{
    if (secs <= 0) {
        return {};
    }
    const QDateTime date = QDateTime::fromSecsSinceEpoch(secs);
    const QLocale locale;
    const qint64 days = date.date().daysTo(now.date());
    if (days == 0) {
        return locale.toString(date.time(), QLocale::ShortFormat);
    }
    if (days > 0 && days < 7) {
        return locale.standaloneDayName(date.date().dayOfWeek(), QLocale::ShortFormat);
    }
    if (date.date().year() == now.date().year()) {
        return locale.toString(date.date(), i18nc("date without year, as in a message list: day and month, see QLocale::toString", "d MMM"));
    }
    return locale.toString(date.date(), QLocale::ShortFormat);
}

bool MessageModel::grouped() const
{
    return m_threaded && !m_thread && m_search.trimmed().isEmpty();
}

QList<MessageModel::Row> MessageModel::query(int limit, int offset, const Row *after) const
{
    QList<Row> rows;
    Database *db = Backend::instance()->database();
    if (!db || (m_folder < 0 && !m_thread)) {
        return rows;
    }
    const bool searching = !m_search.trimmed().isEmpty();
    const bool group = grouped();
    QByteArray sql = "SELECT m.id, m.date, m.subject, m.sender_name, m.sender_address, m.preview, m.attachments, m.folder, f.name, m.thread, ";
    if (group) {
        // The newest message stands for its conversation; unread and
        // starred if any message of it is.
        sql += "(SELECT COUNT(*) FROM message x WHERE x.folder = m.folder AND x.thread = m.thread),"
               " (m.flags & ~3) | (SELECT MIN(x.flags & 1) | MAX(x.flags & 2) FROM message x WHERE x.folder = m.folder AND x.thread = m.thread)";
    } else {
        sql += "1, m.flags";
    }
    sql += " FROM message m JOIN folder f ON f.id = m.folder";
    QByteArrayList where;
    if (m_thread) {
        where.append("m.thread = ?6 AND f.role NOT IN (5, 6)");
    } else if (!(searching && m_everywhere)) {
        // IN on m.folder lets SQLite walk message_date of each inbox in
        // order; a condition on f.role would visit every message first.
        where.append(m_folder == 0 ? "m.folder IN (SELECT id FROM folder WHERE role = 1)" : "m.folder = ?1");
    }
    if (searching) {
        QByteArray found = "m.id IN (SELECT rowid FROM search WHERE search MATCH ?2)";
        if (!m_serverRows.isEmpty()) {
            QByteArrayList ids;
            for (qint64 row : m_serverRows) {
                ids.append(QByteArray::number(row));
            }
            found = "(" + found + " OR m.id IN (" + ids.join(',') + "))";
        }
        where.append(found);
    }
    if (m_unreadOnly) {
        // A conversation counts as unread while one message of it is.
        where.append(group ? "EXISTS (SELECT 1 FROM message x WHERE x.folder = m.folder AND x.thread = m.thread AND x.flags & 1 = 0)" : "m.flags & 1 = 0");
    }
    if (group) {
        // As a row value the condition is a seek in message_folder_thread.
        where.append("NOT EXISTS (SELECT 1 FROM message x WHERE x.folder = m.folder AND x.thread = m.thread"
                     " AND (x.date, x.id) > (m.date, m.id))");
    }
    // Sorted by date, the next page starts after the last row shown
    // instead of counting past all of them (OFFSET).
    const bool keyset = after && m_sort == ByDate;
    if (keyset) {
        where.append(m_ascending ? "(m.date, m.id) > (?7, ?8)" : "(m.date, m.id) < (?7, ?8)");
        offset = 0;
    }
    if (!where.isEmpty()) {
        sql += " WHERE " + where.join(" AND ");
    }
    sql += " ORDER BY ";
    const char *direction = m_ascending ? " ASC, " : " DESC, ";
    switch (m_sort) {
    case BySubject:
        sql += QByteArray("m.subject COLLATE NOCASE") + (m_ascending ? " DESC, " : " ASC, ");
        break;
    case BySender:
        sql += QByteArray("COALESCE(NULLIF(m.sender_name, ''), m.sender_address) COLLATE NOCASE") + (m_ascending ? " DESC, " : " ASC, ");
        break;
    case ByUnread:
        sql += QByteArray("(m.flags & 1)") + (m_ascending ? " DESC, " : " ASC, ");
        break;
    case ByStarred:
        sql += QByteArray("(m.flags & 2)") + direction;
        break;
    case ByAttachments:
        sql += QByteArray("(m.attachments > 0)") + direction;
        break;
    case ByDate:
        break;
    }
    sql += m_sort == ByDate && m_ascending ? "m.date ASC, m.id ASC" : "m.date DESC, m.id DESC";
    sql += " LIMIT ?3 OFFSET ?4";
    Statement q(*db, sql.constData());
    if (!q.isValid()) {
        return rows;
    }
    if (sql.contains("?1")) {
        q.bind(1, m_folder);
    }
    if (searching) {
        q.bind(2, ftsQuery(m_search));
    }
    q.bind(3, qint64(limit)).bind(4, qint64(offset));
    if (m_thread) {
        q.bind(6, m_thread);
    }
    if (keyset) {
        q.bind(7, after->date).bind(8, after->id);
    }
    while (q.step() == Statement::Row) {
        Row r;
        r.id = q.int64(0);
        r.date = q.int64(1);
        r.subject = q.text(2);
        r.senderName = q.text(3);
        r.senderAddress = q.text(4);
        r.preview = q.text(5);
        r.attachments = int(q.int64(6));
        r.folder = q.int64(7);
        r.folderName = q.text(8);
        r.thread = q.int64(9);
        r.threadCount = int(q.int64(10));
        r.flags = int(q.int64(11));
        rows.append(r);
    }
    return rows;
}

void MessageModel::reset()
{
    beginResetModel();
    m_selected.clear();
    m_rows = query(Page + 1, 0);
    m_more = m_rows.size() > Page;
    if (m_more) {
        m_rows.removeLast();
    }
    endResetModel();
    Q_EMIT countChanged();
    Q_EMIT selectionChanged();
}

void MessageModel::refresh(qint64 folder)
{
    // In a search any folder may contribute.
    if ((m_folder < 0 && !m_thread) || (folder && m_folder > 0 && !m_thread && folder != m_folder && m_search.isEmpty())) {
        return;
    }
    // Read as many rows as are shown and merge: both lists have the same
    // order, so rows only appear, disappear or change.
    const int shown = qMax(Page, int(m_rows.size()));
    QList<Row> fresh = query(shown + 1, 0);
    m_more = fresh.size() > shown;
    if (m_more) {
        fresh.removeLast();
    }
    QSet<qint64> freshIds;
    for (const Row &r : std::as_const(fresh)) {
        freshIds.insert(r.id);
    }
    for (int i = int(m_rows.size()) - 1; i >= 0; --i) {
        if (!freshIds.contains(m_rows.at(i).id)) {
            beginRemoveRows({}, i, i);
            m_rows.removeAt(i);
            endRemoveRows();
        }
    }
    for (int i = 0; i < fresh.size(); ++i) {
        if (i < m_rows.size() && m_rows.at(i).id == fresh.at(i).id) {
            if (m_rows.at(i) != fresh.at(i)) {
                m_rows[i] = fresh.at(i);
                Q_EMIT dataChanged(index(i), index(i));
            }
            continue;
        }
        // A row that moved is taken out where it was.
        for (int j = i + 1; j < m_rows.size(); ++j) {
            if (m_rows.at(j).id == fresh.at(i).id) {
                beginRemoveRows({}, j, j);
                m_rows.removeAt(j);
                endRemoveRows();
                break;
            }
        }
        beginInsertRows({}, i, i);
        m_rows.insert(i, fresh.at(i));
        endInsertRows();
    }
    Q_EMIT countChanged();
    // Rows that went away are not selected any more.
    const qsizetype before = m_selected.size();
    m_selected.intersect(freshIds);
    if (before != m_selected.size()) {
        Q_EMIT selectionChanged();
    }
}

void MessageModel::setThreaded(bool threaded)
{
    if (m_threaded == threaded) {
        return;
    }
    m_threaded = threaded;
    Q_EMIT threadedChanged();
    reset();
}

void MessageModel::setThread(qint64 thread)
{
    if (m_thread == thread) {
        return;
    }
    m_thread = thread;
    Q_EMIT threadChanged();
    reset();
}

void MessageModel::setSort(Sort sort)
{
    if (m_sort == sort) {
        return;
    }
    m_sort = sort;
    Q_EMIT sortChanged();
    reset();
}

void MessageModel::setAscending(bool ascending)
{
    if (m_ascending == ascending) {
        return;
    }
    m_ascending = ascending;
    Q_EMIT sortChanged();
    reset();
}

QVariantList MessageModel::messagesOf(qint64 messageId) const
{
    QVariantList result;
    Database *db = Backend::instance()->database();
    if (grouped() && db) {
        Statement q(*db, "SELECT x.id FROM message m JOIN message x ON x.folder = m.folder AND x.thread = m.thread WHERE m.id = ?");
        q.bind(1, messageId);
        while (q.step() == Statement::Row) {
            result.append(q.int64(0));
        }
    }
    if (result.isEmpty()) {
        result.append(messageId);
    }
    return result;
}

void MessageModel::toggleSelected(qint64 messageId)
{
    if (!m_selected.remove(messageId)) {
        m_selected.insert(messageId);
    }
    for (int i = 0; i < m_rows.size(); ++i) {
        if (m_rows.at(i).id == messageId) {
            Q_EMIT dataChanged(index(i), index(i), {SelectedRole});
            break;
        }
    }
    Q_EMIT selectionChanged();
}

void MessageModel::selectAll()
{
    for (const Row &r : std::as_const(m_rows)) {
        m_selected.insert(r.id);
    }
    if (!m_rows.isEmpty()) {
        Q_EMIT dataChanged(index(0), index(int(m_rows.size()) - 1), {SelectedRole});
    }
    Q_EMIT selectionChanged();
}

void MessageModel::clearSelection()
{
    if (m_selected.isEmpty()) {
        return;
    }
    m_selected.clear();
    if (!m_rows.isEmpty()) {
        Q_EMIT dataChanged(index(0), index(int(m_rows.size()) - 1), {SelectedRole});
    }
    Q_EMIT selectionChanged();
}

QVariantList MessageModel::selectedMessages() const
{
    QVariantList result;
    for (const Row &r : std::as_const(m_rows)) {
        if (m_selected.contains(r.id)) {
            result.append(messagesOf(r.id));
        }
    }
    return result;
}

bool MessageModel::selectionRead() const
{
    for (const Row &r : std::as_const(m_rows)) {
        if (m_selected.contains(r.id) && !(r.flags & Seen)) {
            return false;
        }
    }
    return true;
}

bool MessageModel::selectionStarred() const
{
    for (const Row &r : std::as_const(m_rows)) {
        if (m_selected.contains(r.id) && !(r.flags & Flagged)) {
            return false;
        }
    }
    return true;
}

void MessageModel::searchServer()
{
    if (m_search.trimmed().isEmpty() || m_serverPending > 0 || m_folder < 0) {
        return;
    }
    const qint64 folder = m_everywhere ? 0 : m_folder;
    // One answer per folder searched.
    m_serverPending = 1;
    if (folder == 0) {
        if (Database *db = Backend::instance()->database()) {
            Statement q(*db, "SELECT COUNT(*) FROM folder WHERE sync = 1 AND selectable = 1 AND role != 7");
            m_serverPending = q.step() == Statement::Row ? qMax(1, int(q.int64(0))) : 1;
        }
    }
    m_serverAsked = true;
    Q_EMIT searchingServerChanged();
    Backend::instance()->searchServer(folder, m_search.trimmed());
}

qint64 MessageModel::neighbour(qint64 messageId, int step) const
{
    for (int i = 0; i < m_rows.size(); ++i) {
        if (m_rows.at(i).id == messageId) {
            return m_rows.value(i + step).id;
        }
    }
    return 0;
}

void MessageModel::setFolder(qint64 folder)
{
    if (m_folder == folder) {
        return;
    }
    m_folder = folder;
    Q_EMIT folderChanged();
    reset();
}

void MessageModel::setSearch(const QString &search)
{
    if (m_search == search) {
        return;
    }
    m_search = search;
    m_serverRows.clear();
    m_serverPending = 0;
    m_serverAsked = false;
    Q_EMIT searchingServerChanged();
    Q_EMIT searchChanged();
    reset();
}

void MessageModel::setUnreadOnly(bool unreadOnly)
{
    if (m_unreadOnly == unreadOnly) {
        return;
    }
    m_unreadOnly = unreadOnly;
    Q_EMIT unreadOnlyChanged();
    reset();
}

void MessageModel::setSearchEverywhere(bool everywhere)
{
    if (m_everywhere == everywhere) {
        return;
    }
    m_everywhere = everywhere;
    Q_EMIT searchEverywhereChanged();
    if (!m_search.isEmpty()) {
        reset();
    }
}

int MessageModel::rowCount(const QModelIndex &parent) const
{
    return parent.isValid() ? 0 : int(m_rows.size());
}

bool MessageModel::canFetchMore(const QModelIndex &parent) const
{
    return !parent.isValid() && m_more;
}

void MessageModel::fetchMore(const QModelIndex &parent)
{
    if (parent.isValid() || !m_more || m_rows.isEmpty()) {
        return;
    }
    QList<Row> next = query(Page + 1, int(m_rows.size()), &m_rows.constLast());
    m_more = next.size() > Page;
    if (m_more) {
        next.removeLast();
    }
    if (next.isEmpty()) {
        return;
    }
    beginInsertRows({}, int(m_rows.size()), int(m_rows.size() + next.size()) - 1);
    m_rows.append(next);
    endInsertRows();
    Q_EMIT countChanged();
}

QVariant MessageModel::data(const QModelIndex &index, int role) const
{
    if (index.row() < 0 || index.row() >= m_rows.size()) {
        return {};
    }
    const Row &r = m_rows.at(index.row());
    switch (role) {
    case MessageIdRole:
        return r.id;
    case SubjectRole:
        return r.subject.isEmpty() ? i18nc("@item a message without subject", "(No subject)") : r.subject;
    case SenderRole:
        return r.senderName.isEmpty() ? r.senderAddress : r.senderName;
    case SenderAddressRole:
        return r.senderAddress;
    case PreviewRole:
        return r.preview;
    case DateTextRole:
        return dateText(r.date, QDateTime::currentDateTime());
    case UnreadRole:
        return !(r.flags & Seen);
    case StarredRole:
        return bool(r.flags & Flagged);
    case AnsweredRole:
        return bool(r.flags & Answered);
    case ForwardedRole:
        return bool(r.flags & Forwarded);
    case AttachmentsRole:
        return r.attachments;
    case FolderIdRole:
        return r.folder;
    case FolderNameRole:
        return r.folderName;
    case ThreadRole:
        return r.thread;
    case ThreadCountRole:
        return r.threadCount;
    case SelectedRole:
        return m_selected.contains(r.id);
    }
    return {};
}

QHash<int, QByteArray> MessageModel::roleNames() const
{
    return {{MessageIdRole, "messageId"},
            {SubjectRole, "subject"},
            {SenderRole, "sender"},
            {SenderAddressRole, "senderAddress"},
            {PreviewRole, "preview"},
            {DateTextRole, "dateText"},
            {UnreadRole, "unread"},
            {StarredRole, "starred"},
            {AnsweredRole, "answered"},
            {ForwardedRole, "forwarded"},
            {AttachmentsRole, "attachments"},
            {FolderIdRole, "folderId"},
            {FolderNameRole, "folderName"},
            {ThreadRole, "thread"},
            {ThreadCountRole, "threadCount"},
            {SelectedRole, "selected"}};
}

}

#include "moc_messagemodel.cpp"
