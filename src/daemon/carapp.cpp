// SPDX-FileCopyrightText: 2026 masterxq
// SPDX-License-Identifier: GPL-3.0-or-later

#include "carapp.h"

#include "engine.h"
#include "schema.h"
#include "sqlite.h"
#include "store.h"

#include <KLocalizedString>

#include <QDateTime>

using namespace Linauto;

namespace Postling
{

namespace
{
const QString BusName = QStringLiteral("io.github.masterxq.Postling.Car");
const QString MailPrefix = QStringLiteral("/mail/");
// What the notifications name as conversation: a thread.
const QLatin1String ThreadPrefix("postling-thread-");
// Messages of the inboxes shown in the car, the newest ones.
constexpr int CarMessages = 50;

QString pathOf(qint64 message)
{
    return MailPrefix + QString::number(message);
}

QString senderOf(const QString &name, const QString &address)
{
    return name.isEmpty() ? address : name;
}

QString subjectOf(const QString &subject)
{
    return subject.isEmpty() ? i18nc("@info a message without subject", "(No subject)") : subject;
}
}

CarApp::CarApp(Store &store, Engine &engine, QObject *parent)
    : CarAppService(parent)
    , m_store(store)
    , m_engine(engine)
{
    // Which folder changed does not matter: flags of an open message may
    // have changed with it.
    connect(&m_engine, &Engine::folderChanged, this, [this] {
        invalidate();
    });
    connect(&m_engine, &Engine::bodyFetched, this, [this](qint64 message) {
        invalidate({pathOf(message)});
    });
}

bool CarApp::start()
{
    return registerService(BusName);
}

qint64 CarApp::rowOf(const QString &path)
{
    return path.startsWith(MailPrefix) ? path.mid(MailPrefix.size()).toLongLong() : 0;
}

QVariantMap CarApp::screen(const QString &path, const QVariantMap &)
{
    if (path == QLatin1String("/")) {
        return inbox();
    }
    if (const qint64 id = rowOf(path)) {
        return message(id);
    }
    fail(Error::NotFound, i18n("Not available"));
    return {};
}

QVariantMap CarApp::inbox()
{
    ListTemplate list(i18nc("@title the inboxes of all accounts on a car display", "Inbox"));
    list.empty(i18nc("@info", "No messages"));
    Statement q(m_store.database(),
                "SELECT m.id, m.sender_name, m.sender_address, m.subject, m.preview, m.date, m.flags FROM message m "
                "JOIN folder f ON f.id = m.folder WHERE f.role = ? AND m.flags & ? = 0 ORDER BY m.date DESC LIMIT ?");
    q.bind(1, qint64(FolderRole::Inbox)).bind(2, qint64(Deleted | Draft)).bind(3, qint64(CarMessages));
    while (q.step() == Statement::Row) {
        const qint64 id = q.int64(0);
        const QString sender = senderOf(q.text(1), q.text(2));
        const bool unread = !(q.int64(6) & Seen);
        const QString path = pathOf(id);
        Row row(QString::number(id), sender);
        row.text(subjectOf(q.text(3)), q.text(4))
            .push(path)
            .preview(path)
            .time(QDateTime::fromSecsSinceEpoch(q.int64(5)))
            .privacy({sender, unread ? i18nc("@info a message that was not read yet", "New mail") : QString(), false});
        if (unread) {
            row.badge(i18nc("@info:status a message that was not read yet", "New"));
        }
        list.add(row);
    }
    return list;
}

QVariantMap CarApp::message(qint64 id)
{
    Statement q(m_store.database(),
                "SELECT m.sender_name, m.sender_address, m.subject, m.preview, m.date, m.flags, m.body_state, b.plain FROM message m "
                "LEFT JOIN body b ON b.message = m.id WHERE m.id = ?");
    q.bind(1, id);
    if (q.step() != Statement::Row) {
        fail(Error::NotFound, i18n("Not available"));
        return {};
    }
    const QString sender = senderOf(q.text(0), q.text(1));
    const bool unread = !(q.int64(5) & Seen);
    const bool loading = BodyState(q.int64(6)) == BodyState::None;
    QString text = q.text(7).trimmed();
    if (loading) {
        // The text is fetched on demand; bodyFetched brings the screen up to date.
        m_engine.fetchBody(id);
        text = q.text(3);
    } else if (text.isEmpty()) {
        // Only formatted text, or none: what the list shows of it.
        text = q.text(3);
    }
    const QString when = QLocale().toString(QDateTime::fromSecsSinceEpoch(q.int64(4)), QLocale::ShortFormat);
    MessageTemplate page(subjectOf(q.text(2)), i18nc("@info %1 sender of a message, %2 date and time, %3 its text", "%1, %2\n\n%3", sender, when, text), true);
    page.set(QStringLiteral("privacy"), Privacy{sender, QString(), false}.map());
    page.loading(loading);
    if (unread) {
        page.addAction(Action(QStringLiteral("mark-read"), i18nc("@action:button", "Mark as Read")).kind(QStringLiteral("mark-read")).icon(QStringLiteral("mail-mark-read")).style(QStringLiteral("primary")));
    }
    page.addAction(Action(QStringLiteral("phone"), i18nc("@action:button", "Open on Phone")).kind(QStringLiteral("open-on-phone")).icon(QStringLiteral("smartphone")));
    return page;
}

QVariantMap CarApp::activate(const QString &path, const QString &action, const QVariantMap &)
{
    const qint64 id = rowOf(path);
    if (id && action == QLatin1String("mark-read")) {
        m_engine.setFlags({id}, Seen, 0);
        return Result::invalidate({path, QStringLiteral("/")});
    }
    if (id && action == QLatin1String("phone")) {
        return Result::openOnPhone();
    }
    fail(Error::NotFound, i18n("Not available"));
    return {};
}

QString CarApp::resolveConversation(const QString &conversationId)
{
    if (!conversationId.startsWith(ThreadPrefix)) {
        return {};
    }
    // The newest message of the thread in an inbox.
    Statement q(m_store.database(),
                "SELECT m.id FROM message m JOIN folder f ON f.id = m.folder WHERE m.thread = ? AND f.role = ? ORDER BY m.date DESC LIMIT 1");
    q.bind(1, conversationId.mid(ThreadPrefix.size()).toLongLong()).bind(2, qint64(FolderRole::Inbox));
    return q.step() == Statement::Row ? pathOf(q.int64(0)) : QString();
}

}
