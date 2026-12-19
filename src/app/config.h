// SPDX-FileCopyrightText: 2026 masterxq
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <KSharedConfig>

#include <QObject>
#include <QVariant>
#include <qqmlregistration.h>

class QJSEngine;
class QQmlEngine;

namespace Postling
{

// One setting kept in postlingrc: property, getter, setter that writes.
#define POSTLING_SETTING(type, name, setter, group, key, fallback) \
    Q_PROPERTY(type name READ name WRITE setter NOTIFY changed) \
public: \
    type name() const \
    { \
        return read(QStringLiteral(group), QStringLiteral(key), QVariant::fromValue<type>(fallback)).value<type>(); \
    } \
    void setter(const type &value) \
    { \
        write(QStringLiteral(group), QStringLiteral(key), QVariant::fromValue<type>(value)); \
    } \
\
private:

/*
 * The settings of the application and of the service (postlingrc). The
 * service reads the file when it needs a value.
 */
class Config : public QObject
{
    Q_OBJECT
    QML_ELEMENT
    QML_SINGLETON

public:
    // What a swipe over a message in the list does.
    enum SwipeAction {
        SwipeNone,
        SwipeToggleRead,
        SwipeToggleStar,
        SwipeArchive,
        SwipeDelete,
        SwipeSpam,
        SwipeMove,
        SwipeSelect,
    };
    Q_ENUM(SwipeAction)

    // Pictures and other content a message loads from the internet.
    enum RemoteContent {
        RemoteNever,
        RemoteAlways,
    };
    Q_ENUM(RemoteContent)

    // Where a reply puts the text it answers.
    enum QuoteStyle {
        QuoteBelow, // the reply above the quoted text
        QuoteAbove, // the reply below the quoted text
        QuoteNone,
    };
    Q_ENUM(QuoteStyle)

    static Config *instance();
    static Config *create(QQmlEngine *, QJSEngine *);

    // List
    POSTLING_SETTING(int, swipeRight, setSwipeRight, "List", "SwipeRight", int(SwipeToggleRead))
    POSTLING_SETTING(int, swipeLeft, setSwipeLeft, "List", "SwipeLeft", int(SwipeDelete))
    POSTLING_SETTING(bool, threaded, setThreaded, "List", "Threaded", true)
    POSTLING_SETTING(int, sort, setSort, "List", "Sort", 0)
    POSTLING_SETTING(bool, ascending, setAscending, "List", "Ascending", false)
    POSTLING_SETTING(int, previewLines, setPreviewLines, "List", "PreviewLines", 1)
    POSTLING_SETTING(bool, showPictures, setShowPictures, "List", "ShowPictures", true)
    POSTLING_SETTING(bool, showStars, setShowStars, "List", "ShowStars", true)
    // Reading
    POSTLING_SETTING(bool, markReadOnOpen, setMarkReadOnOpen, "Reading", "MarkReadOnOpen", true)
    POSTLING_SETTING(bool, preferHtml, setPreferHtml, "Reading", "PreferHtml", true)
    POSTLING_SETTING(int, remoteContent, setRemoteContent, "Reading", "RemoteContent", int(RemoteNever))
    POSTLING_SETTING(bool, confirmDelete, setConfirmDelete, "Reading", "ConfirmDelete", false)
    POSTLING_SETTING(bool, confirmSpam, setConfirmSpam, "Reading", "ConfirmSpam", false)
    // After a message was deleted or moved from the reading page: the next
    // message instead of the list.
    POSTLING_SETTING(bool, nextAfterDelete, setNextAfterDelete, "Reading", "NextAfterDelete", false)
    // Writing
    POSTLING_SETTING(int, quoteStyle, setQuoteStyle, "Writing", "QuoteStyle", int(QuoteBelow))
    POSTLING_SETTING(bool, confirmSend, setConfirmSend, "Writing", "ConfirmSend", false)
    // Fetching (read by the service)
    POSTLING_SETTING(int, textDays, setTextDays, "Sync", "TextDays", 90)
    POSTLING_SETTING(int, maxTextKiB, setMaxTextKiB, "Sync", "MaxTextKiB", 256)
    POSTLING_SETTING(bool, saveOnMetered, setSaveOnMetered, "Sync", "SaveOnMetered", true)
    POSTLING_SETTING(int, cacheMiB, setCacheMiB, "Sync", "CacheMiB", 500)
    // Notifications (read by the service)
    POSTLING_SETTING(bool, notify, setNotify, "Notifications", "Enabled", true)
    POSTLING_SETTING(bool, notifyContactsOnly, setNotifyContactsOnly, "Notifications", "ContactsOnly", false)
    POSTLING_SETTING(bool, quietTime, setQuietTime, "Notifications", "QuietTime", false)
    // Minutes after midnight
    POSTLING_SETTING(int, quietFrom, setQuietFrom, "Notifications", "QuietFrom", 22 * 60)
    POSTLING_SETTING(int, quietTo, setQuietTo, "Notifications", "QuietTo", 7 * 60)

public:
    // Per account (koa id): name shown as sender, signature, reply address.
    Q_INVOKABLE QString accountValue(const QString &account, const QString &key, const QString &fallback = QString()) const;
    Q_INVOKABLE void setAccountValue(const QString &account, const QString &key, const QString &value);

Q_SIGNALS:
    void changed();

private:
    explicit Config(QObject *parent = nullptr);
    QVariant read(const QString &group, const QString &key, const QVariant &fallback) const;
    void write(const QString &group, const QString &key, const QVariant &value);

    KSharedConfig::Ptr m_config;
};

}
