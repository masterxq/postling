// SPDX-FileCopyrightText: 2026 masterxq
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "store.h"

namespace KMime
{
class Content;
class Message;
}

namespace Postling::Mime
{

// Fills the header fields from a parsed message head. uid, size, flags and
// parts are not touched.
void readHeaders(const KMime::Message &message, Header *header);

// The leaves of a MIME tree as the server described it (BODYSTRUCTURE), with
// their IMAP section numbers and what each is used for.
QList<Part> partsOf(const KMime::Content &root);

// The start of a text for the message list: one line, at most 200 characters.
QString preview(const QString &plain);

// Plain text of an HTML text, for the preview and the search index.
QString htmlToText(const QString &html);

// A message to be written here.
struct Outgoing {
    QString fromName;
    QString fromAddress;
    // Lists as the user wrote them: "Name <address>, address"
    QString to;
    QString cc;
    QString bcc;
    QString replyTo;
    QString subject;
    QString text;
    // Of the message answered: its Message-ID and its References.
    QString inReplyTo;
    QStringList references;
    struct File {
        QString path;
        QString name;
        QString type;
    };
    QList<File> attachments;
};

// Builds the message with CRLF line ends. Fills `header` with what the
// store keeps of it (no uid, no parts).
QByteArray build(const Outgoing &message, Header *header);

// Who a message goes to and from whom, for the envelope of SMTP.
struct Envelope {
    QString from;
    QStringList to;
    QStringList cc;
    QStringList bcc;
};
Envelope envelope(const QByteArray &raw);
// The message as it is transmitted: without the Bcc line.
QByteArray withoutBcc(const QByteArray &raw);

// IMAP flags to MessageFlag bits and back.
int flagsFromImap(const QList<QByteArray> &flags);
QList<QByteArray> flagsToImap(int flags);

}
