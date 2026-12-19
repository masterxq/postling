// SPDX-FileCopyrightText: 2026 masterxq
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <QHash>
#include <QObject>
#include <QUrl>
#include <QVariantList>
#include <qqmlregistration.h>

namespace Postling
{

// One message for the reading page. Follows the database: the text appears
// when the service has fetched it.
class Message : public QObject
{
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(qint64 messageId READ messageId WRITE setMessageId NOTIFY messageIdChanged)
    Q_PROPERTY(bool exists READ exists NOTIFY changed)
    Q_PROPERTY(qint64 folder READ folder NOTIFY changed)
    // FolderRole of the folder the message is in
    Q_PROPERTY(int folderRole READ folderRole NOTIFY changed)
    Q_PROPERTY(qint64 thread READ thread NOTIFY changed)
    Q_PROPERTY(QString subject READ subject NOTIFY changed)
    Q_PROPERTY(QString senderName READ senderName NOTIFY changed)
    Q_PROPERTY(QString senderAddress READ senderAddress NOTIFY changed)
    Q_PROPERTY(QString recipients READ recipients NOTIFY changed)
    Q_PROPERTY(QString cc READ cc NOTIFY changed)
    Q_PROPERTY(QString bcc READ bcc NOTIFY changed)
    Q_PROPERTY(QString replyTo READ replyTo NOTIFY changed)
    Q_PROPERTY(QString dateText READ dateText NOTIFY changed)
    Q_PROPERTY(bool unread READ unread NOTIFY changed)
    Q_PROPERTY(bool starred READ starred NOTIFY changed)
    // The sender offers a way to leave the mailing list.
    Q_PROPERTY(bool canUnsubscribe READ canUnsubscribe NOTIFY changed)
    // 0 not on the device yet, 1 there, 2 the message has no text
    Q_PROPERTY(int bodyState READ bodyState NOTIFY changed)
    // The text is being fetched / could not be fetched.
    Q_PROPERTY(bool loading READ loading NOTIFY loadingChanged)
    Q_PROPERTY(bool loadFailed READ loadFailed NOTIFY loadingChanged)
    Q_PROPERTY(QString plain READ plain NOTIFY changed)
    Q_PROPERTY(QString html READ html NOTIFY changed)
    // The HTML text made fit for a narrow screen, its inline pictures
    // pointing at their files; and the folder those files are in.
    Q_PROPERTY(QString htmlDocument READ htmlDocument NOTIFY changed)
    Q_PROPERTY(QUrl htmlBase READ htmlBase NOTIFY changed)
    // name, type, iconName, sizeText, partId, local, busy
    Q_PROPERTY(QVariantList attachments READ attachments NOTIFY attachmentsChanged)
    // The header lines as the sender wrote them; empty until showSource().
    Q_PROPERTY(QString source READ source NOTIFY sourceChanged)

public:
    explicit Message(QObject *parent = nullptr);

    qint64 messageId() const
    {
        return m_id;
    }
    void setMessageId(qint64 id);
    bool exists() const
    {
        return m_exists;
    }
    qint64 folder() const
    {
        return m_folder;
    }
    int folderRole() const
    {
        return m_folderRole;
    }
    qint64 thread() const
    {
        return m_thread;
    }
    QString subject() const
    {
        return m_subject;
    }
    QString senderName() const
    {
        return m_senderName;
    }
    QString senderAddress() const
    {
        return m_senderAddress;
    }
    QString recipients() const
    {
        return m_recipients;
    }
    QString cc() const
    {
        return m_cc;
    }
    QString bcc() const
    {
        return m_bcc;
    }
    QString replyTo() const
    {
        return m_replyTo;
    }
    QString dateText() const
    {
        return m_dateText;
    }
    bool unread() const
    {
        return m_unread;
    }
    bool starred() const
    {
        return m_starred;
    }
    bool canUnsubscribe() const
    {
        return !m_unsubscribe.isEmpty();
    }
    int bodyState() const
    {
        return m_bodyState;
    }
    bool loading() const
    {
        return m_loading;
    }
    bool loadFailed() const
    {
        return m_loadFailed;
    }
    QString plain() const
    {
        return m_plain;
    }
    QString html() const
    {
        return m_html;
    }
    QString htmlDocument() const;
    QUrl htmlBase() const;
    QVariantList attachments() const;
    QString source() const
    {
        return m_source;
    }

    // The user looks at the message: asks for its text if it is not on the
    // device.
    Q_INVOKABLE void fetchText();
    Q_INVOKABLE void openAttachment(const QString &partId);
    // Into the folder for downloads.
    Q_INVOKABLE void saveAttachment(const QString &partId);
    // Fetches the message as the server has it, for source and saveSource().
    Q_INVOKABLE void showSource();
    // Saves the whole message as a file (.eml) into the folder for downloads.
    Q_INVOKABLE void saveSource();
    // Opens the address the sender gave for leaving the list: a mail to
    // write (returned as mailto: for the composer) or a web page (opened).
    Q_INVOKABLE QString unsubscribe();

Q_SIGNALS:
    void messageIdChanged();
    void changed();
    void loadingChanged();
    void attachmentsChanged();
    void sourceChanged();
    // Something to tell the user in passing.
    void notice(const QString &text);

private:
    enum class Wanted {
        Open,
        Save,
        Source,
        SaveSource,
        // An inline picture: the text is shown again when it is there.
        Show,
    };
    struct Attachment {
        QString partId;
        QString type;
        QString name;
        qint64 size = 0;
        bool local = false;
    };

    void load();
    void want(const QString &partId, Wanted what);
    void arrived(const QString &partId, const QString &file);
    void deliver(const QString &partId, const QString &file, Wanted what);
    QString save(const QString &file, const QString &name);

    qint64 m_id = 0;
    qint64 m_folder = 0;
    int m_folderRole = 0;
    qint64 m_thread = 0;
    bool m_exists = false;
    QString m_subject;
    QString m_senderName;
    QString m_senderAddress;
    QString m_recipients;
    QString m_cc;
    QString m_bcc;
    QString m_replyTo;
    QString m_unsubscribe;
    QString m_dateText;
    bool m_unread = false;
    bool m_starred = false;
    int m_bodyState = 0;
    bool m_loading = false;
    bool m_loadFailed = false;
    QString m_plain;
    QString m_html;
    QString m_source;
    QList<Attachment> m_attachments;
    // Pictures the HTML text refers to: content id -> part
    QHash<QString, Attachment> m_inline;
    // Parts being fetched and what to do with them.
    QHash<QString, Wanted> m_wanted;
};

}
