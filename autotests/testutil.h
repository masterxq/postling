// SPDX-FileCopyrightText: 2026 masterxq
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "sqlite.h"
#include "store.h"

#include <QStringList>
#include <QVariant>

namespace TestUtil
{

inline void bindAll(Postling::Statement &q, const QVariantList &args)
{
    int i = 1;
    for (const QVariant &v : args) {
        if (v.isNull()) {
            q.bindNull(i);
        } else if (v.typeId() == QMetaType::QString) {
            q.bind(i, v.toString());
        } else {
            q.bind(i, v.toLongLong());
        }
        ++i;
    }
}

// First column of the first row, 0 if there is none.
inline qint64 scalar(Postling::Database &db, const char *sql, const QVariantList &args = {})
{
    Postling::Statement q(db, sql);
    if (!q.isValid()) {
        qWarning("bad SQL: %s: %s", sql, qPrintable(db.errorText()));
        return -1;
    }
    bindAll(q, args);
    return q.step() == Postling::Statement::Row ? q.int64(0) : 0;
}

inline QString text(Postling::Database &db, const char *sql, const QVariantList &args = {})
{
    Postling::Statement q(db, sql);
    if (!q.isValid()) {
        qWarning("bad SQL: %s: %s", sql, qPrintable(db.errorText()));
        return QStringLiteral("<bad SQL>");
    }
    bindAll(q, args);
    return q.step() == Postling::Statement::Row ? q.text(0) : QString();
}

// Every row, its columns joined with '|'; NULL is written as "NULL".
inline QStringList rows(Postling::Database &db, const char *sql, int columns, const QVariantList &args = {})
{
    QStringList result;
    Postling::Statement q(db, sql);
    if (!q.isValid()) {
        qWarning("bad SQL: %s: %s", sql, qPrintable(db.errorText()));
        return {QStringLiteral("<bad SQL>")};
    }
    bindAll(q, args);
    while (q.step() == Postling::Statement::Row) {
        QStringList row;
        for (int c = 0; c < columns; ++c) {
            row.append(q.isNull(c) ? QStringLiteral("NULL") : q.text(c));
        }
        result.append(row.join(QLatin1Char('|')));
    }
    return result;
}

inline QList<qint64> ids(Postling::Database &db, const char *sql, const QVariantList &args = {})
{
    QList<qint64> result;
    Postling::Statement q(db, sql);
    if (!q.isValid()) {
        qWarning("bad SQL: %s: %s", sql, qPrintable(db.errorText()));
        return result;
    }
    bindAll(q, args);
    while (q.step() == Postling::Statement::Row) {
        result.append(q.int64(0));
    }
    return result;
}

// Rows of the full text index matching an FTS5 query, ascending.
inline QList<qint64> search(Postling::Database &db, const QString &query)
{
    return ids(db, "SELECT rowid FROM search WHERE search MATCH ? ORDER BY rowid", {query});
}

inline qint64 folderId(Postling::Store &store, qint64 account, const QString &path)
{
    for (const Postling::Store::Folder &f : store.folders(account)) {
        if (f.path == path) {
            return f.id;
        }
    }
    return 0;
}

}
