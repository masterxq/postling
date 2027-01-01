// SPDX-FileCopyrightText: 2026 masterxq
// SPDX-License-Identifier: GPL-3.0-or-later

#include "notifier.h"

#include <KConfigGroup>
#include <KLocalizedString>
#include <KNotification>
#include <KPeople/PersonData>
#include <KPeople/PersonsModel>
#include <KSharedConfig>

#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusPendingCall>
#include <QLoggingCategory>
#include <QTime>

Q_DECLARE_LOGGING_CATEGORY(POSTLINGD)

namespace Postling
{

namespace
{
// More new messages than this in one go are told as one notification.
constexpr int MaxSingle = 4;
const QString AppObjectPath = QStringLiteral("/io/github/masterxq/postling");
}

Notifier::Notifier(Store &store, Engine &engine, QObject *parent)
    : QObject(parent)
    , m_store(store)
    , m_engine(engine)
{
    connect(&m_engine, &Engine::folderChanged, this, [this] {
        lookForNew();
        withdrawRead();
    });
    connect(&m_engine, &Engine::sent, this, [this](qint64 message, const QString &error) {
        // It is tried again and again, but told once.
        if (error.isEmpty()) {
            m_sendErrors.remove(message);
        } else if (m_sendErrors.value(message) != error) {
            m_sendErrors.insert(message, error);
            sendFailed(message, error);
        }
    });
}

bool Notifier::quietNow(int from, int to)
{
    const QTime now = QTime::currentTime();
    const int minute = now.hour() * 60 + now.minute();
    return from <= to ? (minute >= from && minute < to) : (minute >= from || minute < to);
}

bool Notifier::isContact(const QString &address)
{
    if (!m_people) {
        // KPeople belongs to the main thread, as this object does.
        m_people = new KPeople::PersonsModel(this);
    }
    for (int row = 0; row < m_people->rowCount(); ++row) {
        const KPeople::PersonData person(m_people->index(row, 0).data(KPeople::PersonsModel::PersonUriRole).toString());
        const QStringList emails = person.allEmails();
        for (const QString &email : emails) {
            if (email.trimmed().compare(address, Qt::CaseInsensitive) == 0) {
                return true;
            }
        }
    }
    return false;
}

void Notifier::lookForNew()
{
    KSharedConfig::Ptr config = KSharedConfig::openConfig(QStringLiteral("postlingrc"), KConfig::SimpleConfig);
    config->reparseConfiguration();
    const KConfigGroup settings = config->group(QStringLiteral("Notifications"));
    const bool enabled = settings.readEntry("Enabled", true);
    const bool contactsOnly = settings.readEntry("ContactsOnly", false);
    const bool quiet = settings.readEntry("QuietTime", false) && quietNow(settings.readEntry("QuietFrom", 22 * 60), settings.readEntry("QuietTo", 7 * 60));

    for (const Store::Account &account : m_store.accounts()) {
        QList<Store::Unnotified> fresh = m_store.takeUnnotified(account.id);
        if (!enabled || fresh.isEmpty()) {
            continue;
        }
        if (contactsOnly) {
            fresh.removeIf([this](const Store::Unnotified &m) {
                return !isContact(m.senderAddress);
            });
        }
        if (fresh.size() > MaxSingle) {
            showSummary(fresh.last().folder, int(fresh.size()), quiet);
        } else {
            for (const Store::Unnotified &m : std::as_const(fresh)) {
                show(m, quiet);
            }
        }
    }
}

void Notifier::show(const Store::Unnotified &message, bool quiet)
{
    // The popup goes by itself; the card stays with the notifications of
    // the system until the message is read or the user removes it.
    auto *n = new KNotification(QStringLiteral("new-mail"), KNotification::CloseOnTimeout, this);
    n->setComponentName(QStringLiteral("postling"));
    n->setTitle(message.senderName.isEmpty() ? message.senderAddress : message.senderName);
    const QString subject = message.subject.isEmpty() ? i18nc("@info a message without subject", "(No subject)") : message.subject;
    n->setText(message.preview.isEmpty() ? subject : subject + QLatin1Char('\n') + message.preview);
    n->setIconName(QStringLiteral("mail-unread"));
    n->setHint(QStringLiteral("desktop-entry"), QString::fromLatin1(AppId));
    n->setHint(QStringLiteral("category"), QStringLiteral("email.arrived"));
    n->setHint(QStringLiteral("x-kde-conversation-id"), QStringLiteral("postling-thread-%1").arg(message.thread));
    // On a locked screen: that there is mail, not from whom or what.
    n->setHint(QStringLiteral("x-kde-public-summary"), i18nc("@info notification on a locked screen", "New mail"));
    if (quiet) {
        n->setUrgency(KNotification::LowUrgency);
        n->setHint(QStringLiteral("suppress-sound"), true);
    }
    const qint64 row = message.message;
    connect(n->addDefaultAction(i18nc("@action:button", "Open")), &KNotificationAction::activated, this, [this, n, row] {
        openApplication(QStringLiteral("postling:message/%1").arg(row), n->xdgActivationToken());
        n->close();
    });
    connect(n->addAction(i18nc("@action:button", "Mark as read")), &KNotificationAction::activated, this, [this, n, row] {
        m_engine.setFlags({row}, Seen, 0);
        n->close();
    });
    connect(n->addAction(i18nc("@action:button", "Delete")), &KNotificationAction::activated, this, [this, n, row] {
        m_engine.remove({row});
        n->close();
    });
    connect(n, &KNotification::closed, this, [this, row] {
        m_shown.remove(row);
    });
    m_shown.insert(row, n);
    n->sendEvent();
}

void Notifier::showSummary(qint64 folder, int count, bool quiet)
{
    if (m_summary) {
        m_summary->close();
    }
    auto *n = new KNotification(QStringLiteral("new-mail"), KNotification::CloseOnTimeout, this);
    n->setComponentName(QStringLiteral("postling"));
    n->setTitle(i18ncp("@info notification", "%1 new message", "%1 new messages", count));
    n->setText(m_store.account(m_store.folder(folder).account).email);
    n->setIconName(QStringLiteral("mail-unread"));
    n->setHint(QStringLiteral("desktop-entry"), QString::fromLatin1(AppId));
    n->setHint(QStringLiteral("category"), QStringLiteral("email.arrived"));
    n->setHint(QStringLiteral("x-kde-public-summary"), i18nc("@info notification on a locked screen", "New mail"));
    if (quiet) {
        n->setUrgency(KNotification::LowUrgency);
        n->setHint(QStringLiteral("suppress-sound"), true);
    }
    connect(n->addDefaultAction(i18nc("@action:button", "Open")), &KNotificationAction::activated, this, [this, n, folder] {
        openApplication(QStringLiteral("postling:folder/%1").arg(folder), n->xdgActivationToken());
        n->close();
    });
    m_summary = n;
    n->sendEvent();
}

void Notifier::withdrawRead()
{
    // Read or removed, here or on another device: the reason is gone.
    for (auto it = m_shown.begin(); it != m_shown.end();) {
        const Store::MessageRef m = m_store.messageRef(it.key());
        const QPointer<KNotification> n = it.value();
        if (!m.id || (m.flags & Seen)) {
            it = m_shown.erase(it);
            if (n) {
                n->close();
            }
        } else {
            ++it;
        }
    }
}

void Notifier::sendFailed(qint64 message, const QString &error)
{
    Statement q(m_store.database(), "SELECT subject, folder FROM message WHERE id = ?");
    q.bind(1, message);
    if (q.step() != Statement::Row) {
        return;
    }
    const qint64 folder = q.int64(1);
    auto *n = new KNotification(QStringLiteral("send-failed"), KNotification::CloseOnTimeout, this);
    n->setComponentName(QStringLiteral("postling"));
    n->setTitle(i18nc("@info notification", "Message not sent"));
    n->setText(q.text(0) + QLatin1Char('\n') + error);
    n->setIconName(QStringLiteral("mail-send"));
    n->setHint(QStringLiteral("desktop-entry"), QString::fromLatin1(AppId));
    n->setHint(QStringLiteral("category"), QStringLiteral("email.bounced"));
    connect(n->addDefaultAction(i18nc("@action:button", "Open")), &KNotificationAction::activated, this, [this, n, folder] {
        openApplication(QStringLiteral("postling:folder/%1").arg(folder), n->xdgActivationToken());
        n->close();
    });
    n->sendEvent();
}

void Notifier::openApplication(const QString &target, const QString &activationToken)
{
    // The bus starts the application if it does not run.
    QDBusMessage call = QDBusMessage::createMethodCall(QString::fromLatin1(AppId), AppObjectPath, QStringLiteral("org.freedesktop.Application"), QStringLiteral("Open"));
    QVariantMap platformData;
    if (!activationToken.isEmpty()) {
        platformData.insert(QStringLiteral("activation-token"), activationToken);
    }
    call.setArguments({QStringList{target}, platformData});
    QDBusConnection::sessionBus().asyncCall(call);
}

}

#include "moc_notifier.cpp"
