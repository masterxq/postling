// SPDX-FileCopyrightText: 2026 masterxq
// SPDX-License-Identifier: GPL-3.0-or-later

#include "composer.h"
#include "backend.h"
#include "config.h"
#include "schema.h"

#include <KFormat>
#include <KLocalizedString>

#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>
#include <QDateTime>
#include <QFileInfo>
#include <QLocale>
#include <QMimeDatabase>
#include <QRegularExpression>
#include <QUrlQuery>

namespace Postling
{

namespace
{

// "Name <a@b>, c@d" as its parts; commas inside quotes do not split.
QStringList splitAddresses(const QString &list)
{
    QStringList result;
    QString current;
    bool quoted = false;
    for (const QChar c : list) {
        if (c == QLatin1Char('"')) {
            quoted = !quoted;
        }
        if ((c == QLatin1Char(',') || c == QLatin1Char(';')) && !quoted) {
            if (!current.trimmed().isEmpty()) {
                result.append(current.trimmed());
            }
            current.clear();
            continue;
        }
        current.append(c);
    }
    if (!current.trimmed().isEmpty()) {
        result.append(current.trimmed());
    }
    return result;
}

QString bareAddress(const QString &entry)
{
    const qsizetype open = entry.lastIndexOf(QLatin1Char('<'));
    const qsizetype close = entry.lastIndexOf(QLatin1Char('>'));
    return (open >= 0 && close > open ? entry.mid(open + 1, close - open - 1) : entry).trimmed().toLower();
}

bool looksLikeAddress(const QString &address)
{
    static const QRegularExpression pattern(QStringLiteral("^[^@\\s<>,;\"]+@[^@\\s<>,;\"]+\\.[^@\\s<>,;\".]+$"));
    return pattern.match(address).hasMatch();
}

QString prefixed(const QString &subject, const QString &prefix, const QStringList &known)
{
    for (const QString &k : known) {
        if (subject.startsWith(k, Qt::CaseInsensitive)) {
            return subject;
        }
    }
    return prefix + subject;
}

QString quoted(const QString &text)
{
    QString result;
    const QStringList lines = text.split(QLatin1Char('\n'));
    for (const QString &line : lines) {
        result += (line.startsWith(QLatin1Char('>')) ? QLatin1String(">") : QLatin1String("> ")) + line + QLatin1Char('\n');
    }
    return result;
}

}

Composer::Composer(QObject *parent)
    : QObject(parent)
{
    connect(this, &Composer::edited, this, &Composer::markEdited);
    connect(Backend::instance(), &Backend::accountsChanged, this, &Composer::accountsChanged);
    connect(Backend::instance(), &Backend::partFetched, this, [this](qint64 message, const QString &partId, const QString &file) {
        const QString key = QStringLiteral("%1/%2").arg(message).arg(partId);
        if (!m_waiting.remove(key)) {
            return;
        }
        for (int i = int(m_files.size()) - 1; i >= 0; --i) {
            File &f = m_files[i];
            if (f.message == message && f.partId == partId) {
                if (file.isEmpty()) {
                    Q_EMIT failed(i18nc("@info %1 is a file name", "The attachment %1 could not be fetched and was left out.", f.name));
                    m_files.removeAt(i);
                } else {
                    f.path = file;
                    f.size = QFileInfo(file).size();
                }
            }
        }
        Q_EMIT attachmentsChanged();
        Q_EMIT edited();
    });
}

void Composer::markEdited()
{
    if (!m_starting && !m_modified) {
        m_modified = true;
    }
}

QVariantList Composer::accounts() const
{
    QVariantList list;
    if (Database *db = Backend::instance()->database()) {
        Statement q(*db, "SELECT id, email FROM account ORDER BY position, id");
        while (q.step() == Statement::Row) {
            list.append(QVariantMap{{QStringLiteral("id"), q.int64(0)}, {QStringLiteral("email"), q.text(1)}});
        }
    }
    return list;
}

QStringList Composer::ownAddresses() const
{
    QStringList list;
    const QVariantList all = accounts();
    for (const QVariant &a : all) {
        list.append(a.toMap().value(QStringLiteral("email")).toString().toLower());
    }
    return list;
}

QString Composer::koaId() const
{
    if (Database *db = Backend::instance()->database()) {
        Statement q(*db, "SELECT koa_id FROM account WHERE id = ?");
        q.bind(1, m_account);
        if (q.step() == Statement::Row) {
            return q.text(0);
        }
    }
    return {};
}

QString Composer::signature() const
{
    const QString text = Config::instance()->accountValue(koaId(), QStringLiteral("Signature")).trimmed();
    return text.isEmpty() ? QString() : QStringLiteral("\n\n-- \n") + text + QLatin1Char('\n');
}

void Composer::setAccount(qint64 account)
{
    if (m_account == account) {
        return;
    }
    // The signature of the account goes with it.
    const QString before = signature();
    m_account = account;
    const QString after = signature();
    if (before != after && !m_starting) {
        if (!before.isEmpty() && m_text.contains(before)) {
            m_text.replace(before, after);
        } else if (before.isEmpty()) {
            m_text.append(after);
        }
        Q_EMIT edited();
    }
    Q_EMIT accountChanged();
}

void Composer::reset()
{
    m_starting = true;
    m_to.clear();
    m_cc.clear();
    m_bcc.clear();
    m_subject.clear();
    m_text.clear();
    m_cursor = 0;
    m_files.clear();
    m_waiting.clear();
    m_original = 0;
    m_how.clear();
    m_replaces = 0;
}

void Composer::begin()
{
    m_modified = false;
    Q_EMIT accountChanged();
    Q_EMIT attachmentsChanged();
    Q_EMIT edited();
    m_starting = false;
    m_modified = false;
    Q_EMIT started();
}

void Composer::startNew(qint64 folder)
{
    reset();
    qint64 account = folder > 0 ? Backend::instance()->folderAccount(folder) : 0;
    if (!account) {
        account = accounts().value(0).toMap().value(QStringLiteral("id")).toLongLong();
    }
    m_account = account;
    m_text = signature();
    begin();
}

void Composer::startMailto(const QString &url)
{
    startNew(0);
    m_starting = true;
    const QUrl mailto(url);
    m_to = QUrl::fromPercentEncoding(mailto.path(QUrl::FullyEncoded).toUtf8());
    const QUrlQuery query(mailto);
    const auto items = query.queryItems(QUrl::FullyDecoded);
    for (const auto &item : items) {
        const QString key = item.first.toLower();
        if (key == QLatin1String("subject")) {
            m_subject = item.second;
        } else if (key == QLatin1String("body")) {
            m_text = item.second + m_text;
        } else if (key == QLatin1String("cc")) {
            m_cc = item.second;
        } else if (key == QLatin1String("bcc")) {
            m_bcc = item.second;
        } else if (key == QLatin1String("to")) {
            m_to += (m_to.isEmpty() ? QString() : QStringLiteral(", ")) + item.second;
        }
    }
    begin();
}

void Composer::startReply(qint64 message, bool all)
{
    reset();
    Database *db = Backend::instance()->database();
    if (!db) {
        begin();
        return;
    }
    Statement q(*db,
                "SELECT f.account, f.role, m.subject, m.sender_name, m.sender_address, m.recipients, m.cc, m.reply_to, m.date, b.plain"
                " FROM message m JOIN folder f ON f.id = m.folder LEFT JOIN body b ON b.message = m.id WHERE m.id = ?");
    q.bind(1, message);
    if (q.step() != Statement::Row) {
        begin();
        return;
    }
    m_account = q.int64(0);
    m_original = message;
    m_how = QStringLiteral("reply");
    const QStringList own = ownAddresses();
    const QString sender = q.text(3).isEmpty() ? q.text(4) : QStringLiteral("%1 <%2>").arg(q.text(3), q.text(4));
    const bool mine = own.contains(q.text(4).toLower());
    // An answer to an own message goes to those it went to.
    QStringList to = mine ? splitAddresses(q.text(5)) : splitAddresses(q.text(7).isEmpty() ? sender : q.text(7));
    QStringList cc;
    if (all) {
        QSet<QString> seen;
        for (const QString &entry : std::as_const(to)) {
            seen.insert(bareAddress(entry));
        }
        const QStringList others = (mine ? QStringList() : splitAddresses(q.text(5))) + splitAddresses(q.text(6));
        for (const QString &entry : others) {
            const QString address = bareAddress(entry);
            if (!own.contains(address) && !seen.contains(address)) {
                seen.insert(address);
                cc.append(entry);
            }
        }
    }
    m_to = to.join(QLatin1String(", "));
    m_cc = cc.join(QLatin1String(", "));
    m_subject = prefixed(q.text(2), QStringLiteral("Re: "), {QStringLiteral("Re:"), QStringLiteral("AW:"), QStringLiteral("Antwort:")});

    const QLocale locale;
    const QDateTime date = QDateTime::fromSecsSinceEpoch(q.int64(8));
    const QString intro = i18nc("first line of an answer, %1 date and time, %2 who wrote the quoted text", "On %1, %2 wrote:",
                                locale.toString(date, QLocale::ShortFormat), q.text(3).isEmpty() ? q.text(4) : q.text(3));
    const QString quote = intro + QLatin1Char('\n') + quoted(q.text(9).trimmed());
    const QString sig = signature();
    switch (Config::instance()->quoteStyle()) {
    case Config::QuoteAbove:
        m_text = quote + QLatin1Char('\n');
        m_cursor = int(m_text.size());
        m_text += sig;
        break;
    case Config::QuoteNone:
        m_text = sig;
        break;
    default:
        m_text = sig + QStringLiteral("\n\n") + quote;
        break;
    }
    begin();
}

void Composer::takeAttachments(qint64 message)
{
    Database *db = Backend::instance()->database();
    if (!db) {
        return;
    }
    Statement p(*db, "SELECT part_id, name, size, encoding FROM part WHERE message = ? AND kind = 3 ORDER BY part_id");
    p.bind(1, message);
    const qsizetype first = m_files.size();
    while (p.step() == Statement::Row) {
        File f;
        f.message = message;
        f.partId = p.text(0);
        f.name = p.text(1).isEmpty() ? QStringLiteral("attachment") : p.text(1);
        f.size = p.text(3) == QLatin1String("base64") ? p.int64(2) * 3 / 4 : p.int64(2);
        const QString file = partFile(message, f.partId, p.text(1));
        if (QFileInfo::exists(file)) {
            f.path = file;
        } else {
            m_waiting.insert(QStringLiteral("%1/%2").arg(message).arg(f.partId));
            Backend::instance()->fetchPart(message, f.partId);
        }
        m_files.append(f);
    }
    std::sort(m_files.begin() + first, m_files.end(), [](const File &a, const File &b) {
        return partIdLess(a.partId, b.partId);
    });
}

void Composer::startForward(qint64 message)
{
    reset();
    Database *db = Backend::instance()->database();
    if (!db) {
        begin();
        return;
    }
    Statement q(*db,
                "SELECT f.account, m.subject, m.sender_name, m.sender_address, m.recipients, m.cc, m.date, b.plain"
                " FROM message m JOIN folder f ON f.id = m.folder LEFT JOIN body b ON b.message = m.id WHERE m.id = ?");
    q.bind(1, message);
    if (q.step() != Statement::Row) {
        begin();
        return;
    }
    m_account = q.int64(0);
    m_original = message;
    m_how = QStringLiteral("forward");
    m_subject = prefixed(q.text(1), QStringLiteral("Fwd: "), {QStringLiteral("Fwd:"), QStringLiteral("Fw:"), QStringLiteral("WG:")});
    const QLocale locale;
    QString head = i18nc("line above a forwarded message", "-------- Forwarded message --------") + QLatin1Char('\n');
    head += i18nc("header line of a forwarded message", "Subject: %1", q.text(1)) + QLatin1Char('\n');
    head += i18nc("header line of a forwarded message", "Date: %1", locale.toString(QDateTime::fromSecsSinceEpoch(q.int64(6)), QLocale::LongFormat))
        + QLatin1Char('\n');
    head += i18nc("header line of a forwarded message", "From: %1", q.text(2).isEmpty() ? q.text(3) : QStringLiteral("%1 <%2>").arg(q.text(2), q.text(3)))
        + QLatin1Char('\n');
    head += i18nc("header line of a forwarded message", "To: %1", q.text(4)) + QLatin1Char('\n');
    if (!q.text(5).isEmpty()) {
        head += i18nc("header line of a forwarded message", "Cc: %1", q.text(5)) + QLatin1Char('\n');
    }
    m_text = signature() + QStringLiteral("\n\n") + head + QLatin1Char('\n') + q.text(7).trimmed() + QLatin1Char('\n');
    takeAttachments(message);
    begin();
}

void Composer::startDraft(qint64 message)
{
    reset();
    Database *db = Backend::instance()->database();
    if (!db) {
        begin();
        return;
    }
    Statement q(*db,
                "SELECT f.account, m.subject, m.recipients, m.cc, m.bcc, b.plain"
                " FROM message m JOIN folder f ON f.id = m.folder LEFT JOIN body b ON b.message = m.id WHERE m.id = ?");
    q.bind(1, message);
    if (q.step() != Statement::Row) {
        begin();
        return;
    }
    m_account = q.int64(0);
    m_replaces = message;
    m_subject = q.text(1);
    m_to = q.text(2);
    m_cc = q.text(3);
    m_bcc = q.text(4);
    m_text = q.text(5);
    takeAttachments(message);
    begin();
}

QVariantList Composer::attachments() const
{
    QVariantList list;
    const KFormat format;
    const QMimeDatabase mimes;
    for (const File &f : m_files) {
        const QMimeType mime = mimes.mimeTypeForFile(f.name, QMimeDatabase::MatchExtension);
        list.append(QVariantMap{{QStringLiteral("name"), f.name},
                                {QStringLiteral("sizeText"), format.formatByteSize(double(f.size), 0)},
                                {QStringLiteral("iconName"), mime.isValid() ? mime.iconName() : QStringLiteral("mail-attachment")},
                                {QStringLiteral("busy"), f.path.isEmpty()}});
    }
    return list;
}

void Composer::addFile(const QUrl &file)
{
    const QFileInfo info(file.isLocalFile() ? file.toLocalFile() : file.toString());
    if (!info.isFile() || !info.isReadable()) {
        Q_EMIT failed(i18nc("@info %1 is a file name", "%1 cannot be read.", info.fileName()));
        return;
    }
    for (const File &f : std::as_const(m_files)) {
        if (f.path == info.absoluteFilePath()) {
            return;
        }
    }
    File f;
    f.path = info.absoluteFilePath();
    f.name = info.fileName();
    f.size = info.size();
    m_files.append(f);
    Q_EMIT attachmentsChanged();
    Q_EMIT edited();
}

void Composer::removeAttachment(int index)
{
    if (index < 0 || index >= m_files.size()) {
        return;
    }
    m_waiting.remove(QStringLiteral("%1/%2").arg(m_files.at(index).message).arg(m_files.at(index).partId));
    m_files.removeAt(index);
    Q_EMIT attachmentsChanged();
    Q_EMIT edited();
}

bool Composer::canSend() const
{
    return m_account && !busy() && !QString(m_to + m_cc + m_bcc).trimmed().isEmpty();
}

QString Composer::check() const
{
    QStringList wrong;
    for (const QString &list : {m_to, m_cc, m_bcc}) {
        const QStringList entries = splitAddresses(list);
        for (const QString &entry : entries) {
            if (!looksLikeAddress(bareAddress(entry))) {
                wrong.append(entry);
            }
        }
    }
    return wrong.join(QLatin1String(", "));
}

QVariantMap Composer::draft() const
{
    QStringList paths;
    for (const File &f : m_files) {
        if (!f.path.isEmpty()) {
            paths.append(f.path);
        }
    }
    QVariantMap map{{QStringLiteral("account"), qlonglong(m_account)},
                    {QStringLiteral("fromName"), Config::instance()->accountValue(koaId(), QStringLiteral("Name"))},
                    {QStringLiteral("replyTo"), Config::instance()->accountValue(koaId(), QStringLiteral("ReplyTo"))},
                    {QStringLiteral("to"), splitAddresses(m_to).join(QLatin1String(", "))},
                    {QStringLiteral("cc"), splitAddresses(m_cc).join(QLatin1String(", "))},
                    {QStringLiteral("bcc"), splitAddresses(m_bcc).join(QLatin1String(", "))},
                    {QStringLiteral("subject"), m_subject},
                    {QStringLiteral("text"), m_text},
                    {QStringLiteral("attachments"), paths},
                    {QStringLiteral("original"), qlonglong(m_original)},
                    {QStringLiteral("how"), m_how},
                    {QStringLiteral("replaces"), qlonglong(m_replaces)}};
    return map;
}

void Composer::store(const QString &method, bool isSend)
{
    QDBusMessage call =
        QDBusMessage::createMethodCall(QString::fromLatin1(ServiceName), QString::fromLatin1(ObjectPath), QString::fromLatin1(Interface), method);
    call.setArguments({draft()});
    auto *watcher = new QDBusPendingCallWatcher(QDBusConnection::sessionBus().asyncCall(call), this);
    connect(watcher, &QDBusPendingCallWatcher::finished, this, [this, isSend](QDBusPendingCallWatcher *w) {
        w->deleteLater();
        const QDBusPendingReply<qlonglong> reply = *w;
        if (reply.isError() || reply.value() == 0) {
            Q_EMIT failed(isSend ? i18nc("@info", "The message could not be put into the outbox.") : i18nc("@info", "The draft could not be saved."));
            return;
        }
        m_modified = false;
        if (isSend) {
            Q_EMIT sent();
        } else {
            // A later save takes the place of this draft.
            m_replaces = reply.value();
            Q_EMIT saved();
        }
        Q_EMIT edited();
        m_modified = false;
    });
}

void Composer::send()
{
    if (canSend()) {
        store(QStringLiteral("SendMessage"), true);
    }
}

void Composer::saveDraft()
{
    if (m_account && !busy()) {
        store(QStringLiteral("SaveDraft"), false);
    }
}

void Composer::discard()
{
    if (m_replaces) {
        Backend::instance()->remove({m_replaces});
        m_replaces = 0;
    }
    m_modified = false;
}

}

#include "moc_composer.cpp"
