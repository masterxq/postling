// SPDX-FileCopyrightText: 2026 masterxq
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <QObject>
#include <QSet>
#include <QUrl>
#include <QVariantList>
#include <qqmlregistration.h>

namespace Postling
{

/*
 * A message being written: new, an answer, a forwarded message or a draft
 * taken up again. The service stores and sends it.
 */
class Composer : public QObject
{
    Q_OBJECT
    QML_ELEMENT
    // Row of the account the message is sent from
    Q_PROPERTY(qint64 account READ account WRITE setAccount NOTIFY accountChanged)
    // The accounts to choose from: id, email
    Q_PROPERTY(QVariantList accounts READ accounts NOTIFY accountsChanged)
    Q_PROPERTY(QString to MEMBER m_to NOTIFY edited)
    Q_PROPERTY(QString cc MEMBER m_cc NOTIFY edited)
    Q_PROPERTY(QString bcc MEMBER m_bcc NOTIFY edited)
    Q_PROPERTY(QString subject MEMBER m_subject NOTIFY edited)
    Q_PROPERTY(QString text MEMBER m_text NOTIFY edited)
    // Where the cursor belongs after start: in an answer above the quote.
    Q_PROPERTY(int cursorPosition READ cursorPosition NOTIFY started)
    // name, sizeText, iconName, busy (still being fetched)
    Q_PROPERTY(QVariantList attachments READ attachments NOTIFY attachmentsChanged)
    // Attachments are still on their way from the server.
    Q_PROPERTY(bool busy READ busy NOTIFY attachmentsChanged)
    Q_PROPERTY(bool canSend READ canSend NOTIFY edited)
    // Something was written since the start or the last save.
    Q_PROPERTY(bool modified READ modified NOTIFY edited)

public:
    explicit Composer(QObject *parent = nullptr);

    qint64 account() const
    {
        return m_account;
    }
    void setAccount(qint64 account);
    QVariantList accounts() const;
    int cursorPosition() const
    {
        return m_cursor;
    }
    QVariantList attachments() const;
    bool busy() const
    {
        return !m_waiting.isEmpty();
    }
    bool canSend() const;
    bool modified() const
    {
        return m_modified;
    }

    // folder: the folder shown, for the account to write from (0: the first).
    Q_INVOKABLE void startNew(qint64 folder);
    Q_INVOKABLE void startReply(qint64 message, bool all);
    Q_INVOKABLE void startForward(qint64 message);
    // mailto:address?subject=...&body=...
    Q_INVOKABLE void startMailto(const QString &url);
    Q_INVOKABLE void startDraft(qint64 message);

    Q_INVOKABLE void addFile(const QUrl &file);
    Q_INVOKABLE void removeAttachment(int index);
    // Addresses that are not addresses, as text for the user; empty if all
    // are fine.
    Q_INVOKABLE QString check() const;
    Q_INVOKABLE void send();
    Q_INVOKABLE void saveDraft();
    // Throws the message away, also the draft it came from.
    Q_INVOKABLE void discard();

Q_SIGNALS:
    void accountChanged();
    void accountsChanged();
    void edited();
    void started();
    void attachmentsChanged();
    // Stored for sending or as a draft; the page can go.
    void sent();
    void saved();
    void failed(const QString &text);

private:
    struct File {
        QString path;
        QString name;
        qint64 size = 0;
        // Of a message on the server: fetched when not there yet.
        qint64 message = 0;
        QString partId;
    };

    void reset();
    void begin();
    void takeAttachments(qint64 message);
    QVariantMap draft() const;
    void store(const QString &method, bool isSend);
    QString signature() const;
    QString koaId() const;
    QStringList ownAddresses() const;
    void markEdited();

    qint64 m_account = 0;
    QString m_to;
    QString m_cc;
    QString m_bcc;
    QString m_subject;
    QString m_text;
    int m_cursor = 0;
    QList<File> m_files;
    QSet<QString> m_waiting; // "message/part"
    qint64 m_original = 0;
    QString m_how;
    qint64 m_replaces = 0;
    bool m_modified = false;
    bool m_starting = false;
};

}
