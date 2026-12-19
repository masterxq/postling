// SPDX-FileCopyrightText: 2026 masterxq
// SPDX-License-Identifier: GPL-3.0-or-later

#include "mime.h"

#include <KMime/Content>
#include <KMime/Message>

#include <QDateTime>
#include <QFile>
#include <QMimeDatabase>
#include <QRegularExpression>
#include <QUuid>

namespace Postling::Mime
{

namespace
{

template<typename T>
QString addressList(const T *header)
{
    if (!header) {
        return {};
    }
    QStringList result;
    const auto mailboxes = header->mailboxes();
    for (const KMime::Types::Mailbox &m : mailboxes) {
        result.append(m.prettyAddress(KMime::Types::Mailbox::QuoteWhenNecessary));
    }
    return result.join(QLatin1String(", "));
}

QString identifier(const QByteArray &id)
{
    return QString::fromUtf8(id);
}

void collect(const KMime::Content &content, const QString &prefix, bool related, QList<Part> *parts, bool *havePlain, bool *haveHtml)
{
    const auto *type = content.contentType();
    const QByteArray mime = type ? type->mimeType().toLower() : QByteArray("text/plain");
    if (mime.startsWith("multipart/")) {
        int n = 0;
        const bool inRelated = mime == "multipart/related";
        for (const KMime::Content *child : content.contents()) {
            ++n;
            collect(*child, prefix.isEmpty() ? QString::number(n) : prefix + QLatin1Char('.') + QString::number(n), inRelated, parts, havePlain, haveHtml);
        }
        return;
    }

    Part p;
    // A message that is one part has the section 1.
    p.partId = prefix.isEmpty() ? QStringLiteral("1") : prefix;
    p.type = QString::fromLatin1(mime);
    const auto *disposition = content.contentDisposition();
    const bool attachment = disposition && disposition->disposition() == KMime::Headers::CDattachment;
    if (disposition) {
        p.name = disposition->filename();
    }
    if (p.name.isEmpty() && type) {
        p.name = type->name();
    }
    if (const auto *id = content.contentID()) {
        p.contentId = identifier(id->identifier());
    }
    if (const auto *length = content.headerByType("Content-Length")) {
        p.size = length->asUnicodeString().toLongLong();
    }
    if (const auto *encoding = content.contentTransferEncoding()) {
        p.encoding = encoding->asUnicodeString().toLower();
    }
    if (type) {
        p.charset = QString::fromLatin1(type->charset());
    }

    if (!attachment && p.name.isEmpty() && mime == "text/plain" && !*havePlain) {
        p.kind = Part::TextBody;
        *havePlain = true;
    } else if (!attachment && p.name.isEmpty() && mime == "text/html" && !*haveHtml) {
        p.kind = Part::HtmlBody;
        *haveHtml = true;
    } else if (!attachment && related && mime.startsWith("image/") && !p.contentId.isEmpty()) {
        p.kind = Part::InlineImage;
    } else {
        p.kind = Part::Attachment;
    }
    parts->append(p);
}

}

void readHeaders(const KMime::Message &message, Header *header)
{
    if (const auto *h = message.subject()) {
        header->subject = h->asUnicodeString().simplified();
    }
    if (const auto *h = message.from()) {
        const auto mailboxes = h->mailboxes();
        if (!mailboxes.isEmpty()) {
            header->senderName = mailboxes.first().name();
            header->senderAddress = QString::fromUtf8(mailboxes.first().address());
        }
    }
    header->recipients = addressList(message.to());
    header->cc = addressList(message.cc());
    header->bcc = addressList(message.bcc());
    header->replyTo = addressList(message.replyTo());
    if (const auto *h = message.messageID()) {
        header->messageId = identifier(h->identifier());
    }
    if (const auto *h = message.inReplyTo()) {
        const auto ids = h->identifiers();
        if (!ids.isEmpty()) {
            header->inReplyTo = identifier(ids.last());
        }
    }
    if (const auto *h = message.references()) {
        const auto ids = h->identifiers();
        for (const QByteArray &id : ids) {
            header->references.append(identifier(id));
        }
    }
    if (const auto *h = message.date()) {
        const QDateTime date = h->dateTime();
        if (date.isValid()) {
            header->date = date.toSecsSinceEpoch();
        }
    }
    if (const auto *h = message.headerByType("List-Unsubscribe")) {
        header->listUnsubscribe = h->asUnicodeString().simplified();
    }
}

QByteArray build(const Outgoing &out, Header *header)
{
    KMime::Message message;
    KMime::Types::Mailbox from;
    from.setAddress(out.fromAddress.toUtf8());
    from.setName(out.fromName);
    message.from()->addAddress(from);
    message.to()->fromUnicodeString(out.to);
    if (!out.cc.trimmed().isEmpty()) {
        message.cc()->fromUnicodeString(out.cc);
    }
    if (!out.bcc.trimmed().isEmpty()) {
        message.bcc()->fromUnicodeString(out.bcc);
    }
    if (!out.replyTo.trimmed().isEmpty()) {
        message.replyTo()->fromUnicodeString(out.replyTo);
    }
    message.subject()->fromUnicodeString(out.subject);
    message.date()->setDateTime(QDateTime::currentDateTime());
    // The part after the @ of the sender, so that nothing of the device shows.
    const QString domain = out.fromAddress.section(QLatin1Char('@'), 1).isEmpty() ? QStringLiteral("localhost") : out.fromAddress.section(QLatin1Char('@'), 1);
    message.messageID()->setIdentifier((QUuid::createUuid().toString(QUuid::WithoutBraces) + QLatin1Char('@') + domain).toLatin1());
    if (!out.inReplyTo.isEmpty()) {
        message.inReplyTo()->appendIdentifier(out.inReplyTo.toUtf8());
        QStringList references = out.references;
        references.removeAll(out.inReplyTo);
        references.append(out.inReplyTo);
        // Long conversations: the first and the last ones are enough.
        while (references.size() > 20) {
            references.removeAt(1);
        }
        for (const QString &id : std::as_const(references)) {
            message.references()->appendIdentifier(id.toUtf8());
        }
    }
    message.appendHeader(std::make_unique<KMime::Headers::Generic>("MIME-Version"));
    message.headerByType("MIME-Version")->from7BitString("1.0");

    auto fillText = [&out](KMime::Content &content) {
        content.contentType()->setMimeType("text/plain");
        content.contentType()->setCharset("utf-8");
        content.contentTransferEncoding()->setEncoding(KMime::Headers::CEquPr);
        QString text = out.text;
        text.replace(QLatin1String("\r\n"), QLatin1String("\n"));
        if (!text.endsWith(QLatin1Char('\n'))) {
            text.append(QLatin1Char('\n'));
        }
        content.setBody(text.toUtf8());
    };
    if (out.attachments.isEmpty()) {
        fillText(message);
    } else {
        message.contentType()->setMimeType("multipart/mixed");
        message.contentType()->setBoundary(KMime::multiPartBoundary());
        message.contentTransferEncoding()->setEncoding(KMime::Headers::CE7Bit);
        auto text = std::make_unique<KMime::Content>();
        fillText(*text);
        message.appendContent(std::move(text));
        const QMimeDatabase mimes;
        for (const Outgoing::File &file : out.attachments) {
            QFile f(file.path);
            if (!f.open(QIODevice::ReadOnly)) {
                continue;
            }
            auto part = std::make_unique<KMime::Content>();
            const QString type = file.type.isEmpty() ? mimes.mimeTypeForFile(file.path).name() : file.type;
            part->contentType()->setMimeType(type.toLatin1());
            part->contentType()->setName(file.name);
            part->contentDisposition()->setDisposition(KMime::Headers::CDattachment);
            part->contentDisposition()->setFilename(file.name);
            part->contentTransferEncoding()->setEncoding(KMime::Headers::CEbase64);
            part->setBody(f.readAll());
            message.appendContent(std::move(part));
        }
    }
    message.assemble();
    if (header) {
        readHeaders(message, header);
        header->size = message.encodedContent().size();
    }
    return message.encodedContent(KMime::NewlineType::CRLF);
}

Envelope envelope(const QByteArray &raw)
{
    KMime::Message message;
    message.setContent(KMime::CRLFtoLF(raw));
    message.parse();
    Envelope e;
    auto bare = [](const auto *header) {
        QStringList list;
        if (header) {
            const auto mailboxes = header->mailboxes();
            for (const KMime::Types::Mailbox &m : mailboxes) {
                list.append(QString::fromUtf8(m.address()));
            }
        }
        return list;
    };
    const KMime::Message &m = message;
    e.from = bare(m.from()).value(0);
    e.to = bare(m.to());
    e.cc = bare(m.cc());
    e.bcc = bare(m.bcc());
    return e;
}

QByteArray withoutBcc(const QByteArray &raw)
{
    qsizetype headEnd = raw.indexOf("\r\n\r\n");
    if (headEnd < 0) {
        headEnd = raw.size();
    }
    QByteArray head;
    bool skipping = false;
    qsizetype pos = 0;
    while (pos < headEnd) {
        qsizetype end = raw.indexOf("\r\n", pos);
        if (end < 0 || end > headEnd) {
            end = headEnd;
        }
        const QByteArray line = raw.mid(pos, end - pos);
        const bool continuation = line.startsWith(' ') || line.startsWith('\t');
        if (!continuation) {
            skipping = line.left(4).toLower() == "bcc:";
        }
        if (!skipping) {
            head += line + "\r\n";
        }
        pos = end + 2;
    }
    return head + raw.mid(headEnd + 2);
}

QList<Part> partsOf(const KMime::Content &root)
{
    QList<Part> parts;
    bool havePlain = false;
    bool haveHtml = false;
    collect(root, QString(), false, &parts, &havePlain, &haveHtml);
    return parts;
}

QString preview(const QString &plain)
{
    // Quoted lines say nothing new about the message.
    QString text;
    text.reserve(256);
    const auto lines = QStringView(plain).split(QLatin1Char('\n'));
    for (QStringView line : lines) {
        line = line.trimmed();
        if (line.isEmpty() || line.startsWith(QLatin1Char('>'))) {
            continue;
        }
        if (!text.isEmpty()) {
            text.append(QLatin1Char(' '));
        }
        text.append(line);
        if (text.size() > 2000) {
            break;
        }
    }
    // What says nothing in one line of a list: style rules some senders
    // leave in the text, addresses of links, and the invisible characters
    // newsletters pad their first line with.
    static const QRegularExpression rules(QStringLiteral("[^{}]{0,200}\\{[^{}]*:[^{}]*\\}"));
    static const QRegularExpression links(QStringLiteral("<?https?://\\S+"));
    static const QRegularExpression unseen(QStringLiteral("[\\x{00AD}\\x{034F}\\x{200B}-\\x{200F}\\x{2060}\\x{FEFF}]"));
    text.remove(rules);
    text.remove(links);
    text.remove(unseen);
    text = text.simplified();
    if (text.size() > 200) {
        // Not through the middle of a character made of two units.
        text.truncate(text.at(199).isHighSurrogate() ? 199 : 200);
    }
    return text;
}

QString htmlToText(const QString &html)
{
    QString text = html;
    static const QRegularExpression blocks(QStringLiteral("<(head|style|script|title)\\b[^>]*>.*?</\\1\\s*>"),
                                           QRegularExpression::CaseInsensitiveOption | QRegularExpression::DotMatchesEverythingOption);
    static const QRegularExpression comments(QStringLiteral("<!--.*?-->"), QRegularExpression::DotMatchesEverythingOption);
    static const QRegularExpression breaks(QStringLiteral("<(br|/p|/div|/tr|/h[1-6]|/li)\\b[^>]*>"), QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression tags(QStringLiteral("<[^>]*>"));
    static const QRegularExpression entity(QStringLiteral("&(#[xX]?[0-9a-fA-F]+|[a-zA-Z][a-zA-Z0-9]*);"));
    // Tags that mark up text inside a word or a line do not part words.
    static const QRegularExpression inlineTags(
        QStringLiteral("</?(a|abbr|b|big|cite|code|em|font|i|ins|del|label|mark|s|small|span|strike|strong|sub|sup|tt|u|wbr)\\b[^>]*>"),
        QRegularExpression::CaseInsensitiveOption);
    text.remove(blocks);
    text.remove(comments);
    text.replace(breaks, QStringLiteral("\n"));
    text.remove(inlineTags);
    text.replace(tags, QStringLiteral(" "));

    static const QHash<QString, QString> named = {
        {QStringLiteral("nbsp"), QStringLiteral(" ")},  {QStringLiteral("amp"), QStringLiteral("&")},   {QStringLiteral("lt"), QStringLiteral("<")},
        {QStringLiteral("gt"), QStringLiteral(">")},    {QStringLiteral("quot"), QStringLiteral("\"")}, {QStringLiteral("apos"), QStringLiteral("'")},
        {QStringLiteral("auml"), QStringLiteral("ä")},  {QStringLiteral("ouml"), QStringLiteral("ö")},  {QStringLiteral("uuml"), QStringLiteral("ü")},
        {QStringLiteral("Auml"), QStringLiteral("Ä")},  {QStringLiteral("Ouml"), QStringLiteral("Ö")},  {QStringLiteral("Uuml"), QStringLiteral("Ü")},
        {QStringLiteral("szlig"), QStringLiteral("ß")}, {QStringLiteral("euro"), QStringLiteral("€")},  {QStringLiteral("ndash"), QStringLiteral("–")},
        {QStringLiteral("mdash"), QStringLiteral("—")}, {QStringLiteral("zwnj"), QString()},            {QStringLiteral("shy"), QString()},
        {QStringLiteral("rsquo"), QStringLiteral("’")}, {QStringLiteral("lsquo"), QStringLiteral("‘")}, {QStringLiteral("rdquo"), QStringLiteral("”")},
        {QStringLiteral("ldquo"), QStringLiteral("“")}, {QStringLiteral("bdquo"), QStringLiteral("„")}, {QStringLiteral("sbquo"), QStringLiteral("‚")},
        {QStringLiteral("laquo"), QStringLiteral("«")}, {QStringLiteral("raquo"), QStringLiteral("»")}, {QStringLiteral("hellip"), QStringLiteral("…")},
        {QStringLiteral("copy"), QStringLiteral("©")},  {QStringLiteral("reg"), QStringLiteral("®")},   {QStringLiteral("trade"), QStringLiteral("™")},
        {QStringLiteral("bull"), QStringLiteral("•")},  {QStringLiteral("middot"), QStringLiteral("·")}, {QStringLiteral("deg"), QStringLiteral("°")},
        {QStringLiteral("sect"), QStringLiteral("§")},  {QStringLiteral("pound"), QStringLiteral("£")}, {QStringLiteral("yen"), QStringLiteral("¥")},
        {QStringLiteral("cent"), QStringLiteral("¢")},  {QStringLiteral("times"), QStringLiteral("×")}, {QStringLiteral("frac12"), QStringLiteral("½")},
        {QStringLiteral("eacute"), QStringLiteral("é")}, {QStringLiteral("egrave"), QStringLiteral("è")}, {QStringLiteral("ecirc"), QStringLiteral("ê")},
        {QStringLiteral("aacute"), QStringLiteral("á")}, {QStringLiteral("agrave"), QStringLiteral("à")}, {QStringLiteral("acirc"), QStringLiteral("â")},
        {QStringLiteral("ccedil"), QStringLiteral("ç")}, {QStringLiteral("ntilde"), QStringLiteral("ñ")}, {QStringLiteral("oacute"), QStringLiteral("ó")},
        {QStringLiteral("iacute"), QStringLiteral("í")}, {QStringLiteral("uacute"), QStringLiteral("ú")}, {QStringLiteral("ocirc"), QStringLiteral("ô")},
        {QStringLiteral("aring"), QStringLiteral("å")}, {QStringLiteral("oslash"), QStringLiteral("ø")}, {QStringLiteral("aelig"), QStringLiteral("æ")},
        {QStringLiteral("ensp"), QStringLiteral(" ")},  {QStringLiteral("emsp"), QStringLiteral(" ")},  {QStringLiteral("thinsp"), QStringLiteral(" ")},
        {QStringLiteral("rarr"), QStringLiteral("→")},  {QStringLiteral("larr"), QStringLiteral("←")},  {QStringLiteral("zwj"), QString()},
    };
    QString result;
    result.reserve(text.size());
    qsizetype last = 0;
    auto it = entity.globalMatch(text);
    while (it.hasNext()) {
        const auto m = it.next();
        result.append(QStringView(text).mid(last, m.capturedStart() - last));
        last = m.capturedEnd();
        const QString name = m.captured(1);
        if (name.startsWith(QLatin1Char('#'))) {
            bool ok = false;
            const bool hex = name.size() > 1 && (name.at(1) == QLatin1Char('x') || name.at(1) == QLatin1Char('X'));
            const uint code = hex ? name.mid(2).toUInt(&ok, 16) : name.mid(1).toUInt(&ok, 10);
            if (ok && code > 0 && code <= 0x10FFFF) {
                // Invisible fillers of newsletters would end up in the preview.
                if (code != 0x200B && code != 0x200C && code != 0x200D && code != 0xFEFF && code != 0x34F && code != 0xAD) {
                    result.append(QString::fromUcs4(reinterpret_cast<const char32_t *>(&code), 1));
                }
            }
        } else {
            result.append(named.value(name, QStringLiteral(" ")));
        }
    }
    result.append(QStringView(text).mid(last));
    static const QRegularExpression invisible(QStringLiteral("[\\x{200B}-\\x{200D}\\x{FEFF}\\x{034F}\\x{00AD}]"));
    result.remove(invisible);
    return result;
}

int flagsFromImap(const QList<QByteArray> &flags)
{
    int result = 0;
    for (const QByteArray &f : flags) {
        const QByteArray flag = f.toLower();
        if (flag == "\\seen") {
            result |= Seen;
        } else if (flag == "\\flagged") {
            result |= Flagged;
        } else if (flag == "\\answered") {
            result |= Answered;
        } else if (flag == "$forwarded") {
            result |= Forwarded;
        } else if (flag == "\\draft") {
            result |= Draft;
        } else if (flag == "\\deleted") {
            result |= Deleted;
        }
    }
    return result;
}

QList<QByteArray> flagsToImap(int flags)
{
    QList<QByteArray> result;
    if (flags & Seen) {
        result.append("\\Seen");
    }
    if (flags & Flagged) {
        result.append("\\Flagged");
    }
    if (flags & Answered) {
        result.append("\\Answered");
    }
    if (flags & Forwarded) {
        result.append("$Forwarded");
    }
    if (flags & Draft) {
        result.append("\\Draft");
    }
    if (flags & Deleted) {
        result.append("\\Deleted");
    }
    return result;
}

}
