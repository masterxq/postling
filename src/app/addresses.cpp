// SPDX-FileCopyrightText: 2026 masterxq
// SPDX-License-Identifier: GPL-3.0-or-later

#include "addresses.h"
#include "backend.h"

#include <KPeople/PersonData>
#include <KPeople/PersonsModel>
#include <KPeopleBackend/AbstractContact>

#include <QCoreApplication>
#include <QImage>
#include <QJSEngine>
#include <QRegularExpression>
#include <QSet>
#include <QTimer>
#include <QUrl>

namespace Postling
{

static Addresses *s_addresses = nullptr;

Addresses::Addresses(QObject *parent)
    : QObject(parent)
{
}

Addresses *Addresses::instance()
{
    if (!s_addresses) {
        s_addresses = new Addresses(QCoreApplication::instance());
    }
    return s_addresses;
}

Addresses *Addresses::create(QQmlEngine *, QJSEngine *)
{
    Addresses *addresses = instance();
    QJSEngine::setObjectOwnership(addresses, QJSEngine::CppOwnership);
    return addresses;
}

void Addresses::load()
{
    if (!m_model) {
        // KPeople belongs to the main thread, and so does this object.
        m_model = new KPeople::PersonsModel(this);
        auto stale = [this] {
            m_stale = true;
            // The model fills itself bit by bit: one reading for all of it.
            if (m_wanted && !m_pending) {
                m_pending = true;
                QTimer::singleShot(300, this, [this] {
                    m_pending = false;
                    load();
                });
            }
        };
        connect(m_model, &QAbstractItemModel::modelReset, this, stale);
        connect(m_model, &QAbstractItemModel::rowsInserted, this, stale);
        connect(m_model, &QAbstractItemModel::rowsRemoved, this, stale);
        connect(m_model, &QAbstractItemModel::dataChanged, this, stale);
    }
    if (!m_stale) {
        return;
    }
    m_stale = false;
    m_contacts.clear();
    m_byAddress.clear();
    for (int row = 0; row < m_model->rowCount(); ++row) {
        const QString uri = m_model->index(row, 0).data(KPeople::PersonsModel::PersonUriRole).toString();
        const KPeople::PersonData person(uri);
        const QStringList emails = person.allEmails();
        for (const QString &email : emails) {
            const QString address = email.trimmed().toLower();
            if (address.isEmpty() || m_byAddress.contains(address)) {
                continue;
            }
            m_byAddress.insert(address, int(m_contacts.size()));
            m_contacts.append({person.name(), email.trimmed(), uri});
        }
    }
    ++m_revision;
    Q_EMIT revisionChanged();
}

void Addresses::read()
{
    m_wanted = true;
    load();
}

QString Addresses::picture(const QString &address)
{
    const QString key = address.trimmed().toLower();
    const auto it = m_byAddress.constFind(key);
    if (it == m_byAddress.constEnd()) {
        return QString();
    }
    Contact &contact = m_contacts[*it];
    if (!contact.asked) {
        contact.asked = true;
        const QVariant value = KPeople::PersonData(contact.uri).contactCustomProperty(KPeople::AbstractContact::PictureProperty);
        QImage image = value.userType() == QMetaType::QImage ? value.value<QImage>() : QImage();
        if (image.isNull() && value.toUrl().isLocalFile()) {
            image.load(value.toUrl().toLocalFile());
        }
        contact.picture = !image.isNull();
    }
    if (!contact.picture) {
        return QString();
    }
    // The revision makes the address of a changed picture a new one.
    return QStringLiteral("image://kpeople-avatar/%1#%2").arg(QString::fromLatin1(contact.uri.toUtf8().toBase64())).arg(m_revision);
}

bool Addresses::isContact(const QString &address)
{
    load();
    return m_byAddress.contains(address.trimmed().toLower());
}

QVariantList Addresses::suggest(const QString &text, int limit)
{
    QVariantList result;
    const QString needle = text.trimmed();
    if (needle.size() < 2) {
        return result;
    }
    load();
    QSet<QString> seen;
    auto add = [&](const QString &name, const QString &address) {
        if (seen.contains(address.toLower()) || result.size() >= limit) {
            return;
        }
        seen.insert(address.toLower());
        QString entry = address;
        if (!name.isEmpty() && name.compare(address, Qt::CaseInsensitive) != 0) {
            const bool quote = name.contains(QLatin1Char(',')) || name.contains(QLatin1Char('"')) || name.contains(QLatin1Char('<'));
            entry = (quote ? QLatin1Char('"') + QString(name).remove(QLatin1Char('"')) + QLatin1Char('"') : name) + QStringLiteral(" <") + address
                + QLatin1Char('>');
        }
        result.append(QVariantMap{{QStringLiteral("name"), name}, {QStringLiteral("address"), address}, {QStringLiteral("entry"), entry}});
    };
    for (const Contact &c : std::as_const(m_contacts)) {
        if (c.name.contains(needle, Qt::CaseInsensitive) || c.address.contains(needle, Qt::CaseInsensitive)) {
            add(c.name, c.address);
        }
    }
    // People who wrote: the ones heard from last come first.
    if (Database *db = Backend::instance()->database(); db && result.size() < limit) {
        // The sender column of the search index: words of the name and the
        // address that begin with what was typed. A LIKE '%...%' would read
        // every message.
        Statement q(*db,
                    "SELECT m.sender_name, m.sender_address, MAX(m.date) FROM message m WHERE m.sender_address != ''"
                    " AND m.id IN (SELECT rowid FROM search WHERE search MATCH ?1) GROUP BY lower(m.sender_address) ORDER BY 3 DESC LIMIT 20");
        QStringList terms;
        const QStringList words = needle.split(QRegularExpression(QStringLiteral("[\\s@.<>,;\"]+")), Qt::SkipEmptyParts);
        for (const QString &word : words) {
            terms.append(QLatin1Char('"') + QString(word).replace(QLatin1Char('"'), QLatin1String("\"\"")) + QLatin1String("\"*"));
        }
        q.bind(1, QStringLiteral("sender : (%1)").arg(terms.join(QLatin1Char(' '))));
        while (q.step() == Statement::Row) {
            // Addresses nobody reads are of no use here.
            if (q.text(1).contains(QLatin1String("noreply"), Qt::CaseInsensitive) || q.text(1).contains(QLatin1String("no-reply"), Qt::CaseInsensitive)) {
                continue;
            }
            add(q.text(0), q.text(1));
        }
    }
    return result;
}

static qsizetype lastSeparator(const QString &field)
{
    bool quoted = false;
    qsizetype last = -1;
    for (qsizetype i = 0; i < field.size(); ++i) {
        const QChar c = field.at(i);
        if (c == QLatin1Char('"')) {
            quoted = !quoted;
        } else if ((c == QLatin1Char(',') || c == QLatin1Char(';')) && !quoted) {
            last = i;
        }
    }
    return last;
}

QString Addresses::lastPart(const QString &field) const
{
    return field.mid(lastSeparator(field) + 1).trimmed();
}

QString Addresses::withLastPart(const QString &field, const QString &entry) const
{
    const qsizetype last = lastSeparator(field);
    return (last < 0 ? QString() : field.left(last + 1) + QLatin1Char(' ')) + entry + QStringLiteral(", ");
}

}

#include "moc_addresses.cpp"
