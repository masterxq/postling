// SPDX-FileCopyrightText: 2026 masterxq
// SPDX-License-Identifier: GPL-3.0-or-later

#include "message.h"
#include "backend.h"
#include "schema.h"

#include <KFormat>
#include <KLocalizedString>

#include <QDateTime>
#include <QDesktopServices>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QLocale>
#include <QMimeDatabase>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QUrl>

namespace Postling
{

Message::Message(QObject *parent)
    : QObject(parent)
{
    Backend *backend = Backend::instance();
    connect(backend, &Backend::folderChanged, this, [this](qint64) {
        // A message that was moved is in another folder now.
        if (m_id) {
            load();
        }
    });
    connect(backend, &Backend::bodyFetched, this, [this](qint64 message, bool ok) {
        if (message != m_id) {
            return;
        }
        m_loading = false;
        m_loadFailed = !ok;
        load();
        Q_EMIT loadingChanged();
    });
    connect(backend, &Backend::partFetched, this, [this](qint64 message, const QString &partId, const QString &file) {
        if (message == m_id) {
            arrived(partId, file);
        }
    });
}

void Message::setMessageId(qint64 id)
{
    if (m_id == id) {
        return;
    }
    m_id = id;
    m_loading = false;
    m_loadFailed = false;
    m_wanted.clear();
    m_source.clear();
    Q_EMIT messageIdChanged();
    load();
    Q_EMIT loadingChanged();
    Q_EMIT sourceChanged();
}

void Message::load()
{
    m_exists = false;
    m_attachments.clear();
    m_inline.clear();
    m_plain.clear();
    m_html.clear();
    Database *db = Backend::instance()->database();
    if (db && m_id) {
        Statement q(*db,
                    "SELECT m.folder, m.subject, m.sender_name, m.sender_address, m.recipients, m.cc, m.date, m.flags, m.body_state, b.plain, b.html,"
                    " f.role, m.thread, m.bcc, m.reply_to, m.list_unsubscribe"
                    " FROM message m JOIN folder f ON f.id = m.folder LEFT JOIN body b ON b.message = m.id WHERE m.id = ?");
        q.bind(1, m_id);
        if (q.step() == Statement::Row) {
            m_exists = true;
            m_folder = q.int64(0);
            m_subject = q.text(1);
            if (m_subject.isEmpty()) {
                m_subject = i18nc("@item a message without subject", "(No subject)");
            }
            m_senderName = q.text(2);
            m_senderAddress = q.text(3);
            m_recipients = q.text(4);
            m_cc = q.text(5);
            const QDateTime date = QDateTime::fromSecsSinceEpoch(q.int64(6));
            const QLocale locale;
            m_dateText = i18nc("date and time of a message, %1 the date, %2 the time", "%1, %2", locale.toString(date.date(), QLocale::LongFormat),
                               locale.toString(date.time(), QLocale::ShortFormat));
            const int flags = int(q.int64(7));
            m_unread = !(flags & Seen);
            m_starred = flags & Flagged;
            m_bodyState = int(q.int64(8));
            m_plain = q.text(9);
            m_html = q.text(10);
            m_folderRole = int(q.int64(11));
            m_thread = q.int64(12);
            m_bcc = q.text(13);
            m_replyTo = q.text(14);
            m_unsubscribe = q.text(15);
        }
        Statement p(*db, "SELECT part_id, type, name, size, encoding, local FROM part WHERE message = ? AND kind = 3 ORDER BY part_id");
        p.bind(1, m_id);
        while (p.step() == Statement::Row) {
            Attachment a;
            a.partId = p.text(0);
            a.type = p.text(1);
            a.name = p.text(2);
            // Base64 makes a file a third larger than it is.
            a.size = p.text(4) == QLatin1String("base64") ? p.int64(3) * 3 / 4 : p.int64(3);
            a.local = p.int64(5) != 0 && QFileInfo::exists(partFile(m_id, a.partId, a.name));
            m_attachments.append(a);
        }
        std::sort(m_attachments.begin(), m_attachments.end(), [](const Attachment &a, const Attachment &b) {
            return partIdLess(a.partId, b.partId);
        });
    }
    if (db && m_id && !m_html.isEmpty()) {
        Statement p(*db, "SELECT part_id, type, name, content_id, local FROM part WHERE message = ? AND kind = 2 AND content_id != ''");
        p.bind(1, m_id);
        while (p.step() == Statement::Row) {
            Attachment a;
            a.partId = p.text(0);
            a.type = p.text(1);
            a.name = p.text(2);
            a.local = p.int64(4) != 0 && QFileInfo::exists(partFile(m_id, a.partId, a.name));
            m_inline.insert(p.text(3), a);
        }
        // Pictures that belong to the text are fetched with it.
        for (const Attachment &a : std::as_const(m_inline)) {
            if (!a.local && !m_wanted.contains(a.partId)) {
                m_wanted.insert(a.partId, Wanted::Show);
                Backend::instance()->fetchPart(m_id, a.partId);
            }
        }
    }
    if (m_bodyState != 0 && m_loading) {
        m_loading = false;
        Q_EMIT loadingChanged();
    }
    Q_EMIT changed();
    Q_EMIT attachmentsChanged();
}

QString Message::htmlDocument() const
{
    if (m_html.isEmpty()) {
        return {};
    }
    QString html = m_html;
    // Inline pictures: cid:<content id> becomes the file of the part.
    static const QRegularExpression cid(QStringLiteral("cid:([^\"'\\s>)]+)"), QRegularExpression::CaseInsensitiveOption);
    QString result;
    qsizetype last = 0;
    auto it = cid.globalMatch(html);
    while (it.hasNext()) {
        const auto match = it.next();
        result += QStringView(html).mid(last, match.capturedStart() - last);
        const auto part = m_inline.constFind(match.captured(1));
        if (part != m_inline.constEnd() && part->local) {
            result += QUrl::fromLocalFile(partFile(m_id, part->partId, part->name)).toString(QUrl::FullyEncoded);
        } else {
            result += match.captured(0);
        }
        last = match.capturedEnd();
    }
    result += QStringView(html).mid(last);
    // Fit for a narrow screen: the width of the device, nothing wider than
    // it, a light page as senders expect.
    static const QString head = QStringLiteral(
        "<meta name=\"viewport\" content=\"width=device-width, initial-scale=1\">"
        "<style>html{background:#fff;color:#16181b}body{margin:12px;font-family:sans-serif;overflow-wrap:anywhere}"
        "img,video{max-width:100%!important;height:auto!important}table{max-width:100%!important}pre{white-space:pre-wrap}"
        "blockquote{margin:0 0 0 .6em;padding-left:.6em;border-left:3px solid #c5cbd3}</style>");
    static const QRegularExpression headTag(QStringLiteral("<head[^>]*>"), QRegularExpression::CaseInsensitiveOption);
    const auto match = headTag.match(result);
    if (match.hasMatch()) {
        result.insert(match.capturedEnd(), head);
    } else {
        result.prepend(QStringLiteral("<!DOCTYPE html><html><head><meta charset=\"utf-8\">") + head + QStringLiteral("</head>"));
    }
    return result;
}

QUrl Message::htmlBase() const
{
    return QUrl::fromLocalFile(partsPath() + QLatin1Char('/'));
}

QVariantList Message::attachments() const
{
    QVariantList list;
    const KFormat format;
    const QMimeDatabase mimes;
    for (const Attachment &a : m_attachments) {
        QMimeType mime = mimes.mimeTypeForName(a.type);
        if (!mime.isValid() || mime.isDefault()) {
            mime = mimes.mimeTypeForFile(a.name, QMimeDatabase::MatchExtension);
        }
        list.append(QVariantMap{{QStringLiteral("partId"), a.partId},
                                {QStringLiteral("type"), a.type},
                                {QStringLiteral("name"), a.name.isEmpty() ? i18nc("@item an attachment without a file name", "Attachment") : a.name},
                                {QStringLiteral("iconName"), mime.isValid() ? mime.iconName() : QStringLiteral("mail-attachment")},
                                {QStringLiteral("sizeText"), format.formatByteSize(double(a.size), 0)},
                                {QStringLiteral("local"), a.local},
                                {QStringLiteral("busy"), m_wanted.contains(a.partId)}});
    }
    return list;
}

void Message::fetchText()
{
    if (!m_exists || m_bodyState != 0 || m_loading) {
        return;
    }
    m_loading = true;
    m_loadFailed = false;
    Q_EMIT loadingChanged();
    Backend::instance()->fetchBody(m_id);
}

void Message::want(const QString &partId, Wanted what)
{
    if (!m_exists) {
        return;
    }
    QString name;
    bool local = false;
    for (const Attachment &a : std::as_const(m_attachments)) {
        if (a.partId == partId) {
            name = a.name;
            local = a.local;
        }
    }
    if (partId.isEmpty()) {
        name = QStringLiteral("message.eml");
        local = QFileInfo::exists(partFile(m_id, QStringLiteral("0"), name));
    }
    if (local) {
        deliver(partId, partFile(m_id, partId.isEmpty() ? QStringLiteral("0") : partId, name), what);
        return;
    }
    const bool asked = m_wanted.contains(partId);
    m_wanted.insert(partId, what);
    if (!asked) {
        Backend::instance()->fetchPart(m_id, partId);
    }
    Q_EMIT attachmentsChanged();
}

void Message::arrived(const QString &partId, const QString &file)
{
    const auto it = m_wanted.constFind(partId);
    if (it == m_wanted.constEnd()) {
        return;
    }
    const Wanted what = *it;
    m_wanted.erase(it);
    load();
    if (file.isEmpty()) {
        if (what != Wanted::Show)
            Q_EMIT notice(partId.isEmpty() ? i18nc("@info", "The message could not be fetched.") : i18nc("@info", "The attachment could not be fetched."));
        return;
    }
    deliver(partId, file, what);
}

void Message::deliver(const QString &, const QString &file, Wanted what)
{
    switch (what) {
    case Wanted::Show:
        break;
    case Wanted::Open:
        if (!QDesktopServices::openUrl(QUrl::fromLocalFile(file))) {
            Q_EMIT notice(i18nc("@info", "No application opens this file."));
        }
        break;
    case Wanted::Save: {
        const QString saved = save(file, QFileInfo(file).fileName());
        Q_EMIT notice(saved.isEmpty() ? i18nc("@info", "The file could not be saved.")
                                      : i18nc("@info %1 is a file name", "Saved as %1 in the downloads", QFileInfo(saved).fileName()));
        break;
    }
    case Wanted::Source: {
        QFile f(file);
        if (f.open(QIODevice::ReadOnly)) {
            // The header lines end at the first empty line.
            const QByteArray data = f.read(256 * 1024);
            qsizetype end = data.indexOf("\n\n");
            const qsizetype crlf = data.indexOf("\r\n\r\n");
            if (crlf >= 0 && (end < 0 || crlf < end)) {
                end = crlf;
            }
            m_source = QString::fromUtf8(end < 0 ? data : data.left(end)).remove(QLatin1Char('\r'));
            Q_EMIT sourceChanged();
        }
        break;
    }
    case Wanted::SaveSource: {
        QString name = m_subject;
        name.replace(QRegularExpression(QStringLiteral("[/\\\\:*?\"<>|\\x00-\\x1f]")), QStringLiteral("_"));
        const QString saved = save(file, name.left(80).trimmed() + QStringLiteral(".eml"));
        Q_EMIT notice(saved.isEmpty() ? i18nc("@info", "The file could not be saved.")
                                      : i18nc("@info %1 is a file name", "Saved as %1 in the downloads", QFileInfo(saved).fileName()));
        break;
    }
    }
}

QString Message::save(const QString &file, const QString &name)
{
    const QString folder = QStandardPaths::writableLocation(QStandardPaths::DownloadLocation);
    if (folder.isEmpty() || !QDir().mkpath(folder)) {
        return {};
    }
    const QFileInfo info(name);
    QString target = folder + QLatin1Char('/') + name;
    for (int n = 1; QFileInfo::exists(target) && n < 1000; ++n) {
        const QString suffix = info.suffix().isEmpty() ? QString() : QLatin1Char('.') + info.suffix();
        target = QStringLiteral("%1/%2 (%3)%4").arg(folder, info.completeBaseName()).arg(n).arg(suffix);
    }
    return QFile::copy(file, target) ? target : QString();
}

void Message::openAttachment(const QString &partId)
{
    want(partId, Wanted::Open);
}

void Message::saveAttachment(const QString &partId)
{
    want(partId, Wanted::Save);
}

void Message::showSource()
{
    want(QString(), Wanted::Source);
}

void Message::saveSource()
{
    want(QString(), Wanted::SaveSource);
}

QString Message::unsubscribe()
{
    // List-Unsubscribe: <mailto:...>, <https://...>
    static const QRegularExpression entry(QStringLiteral("<([^>]+)>"));
    QString mail;
    QString web;
    auto it = entry.globalMatch(m_unsubscribe);
    while (it.hasNext()) {
        const QString url = it.next().captured(1).trimmed();
        if (url.startsWith(QLatin1String("mailto:"), Qt::CaseInsensitive) && mail.isEmpty()) {
            mail = url;
        } else if (url.startsWith(QLatin1String("https:"), Qt::CaseInsensitive) && web.isEmpty()) {
            web = url;
        }
    }
    if (!web.isEmpty()) {
        QDesktopServices::openUrl(QUrl(web));
        return {};
    }
    return mail;
}

}

#include "moc_message.cpp"
