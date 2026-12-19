// SPDX-FileCopyrightText: 2026 masterxq
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <QHash>
#include <QObject>
#include <QVariantList>
#include <qqmlregistration.h>

class QJSEngine;
class QQmlEngine;
namespace KPeople
{
class PersonsModel;
}

namespace Postling
{

/*
 * Whom the user may want to write to: the contacts of the system (KPeople)
 * and the people who wrote to the user. Also names a contact's picture for
 * an address. The contacts are read when first needed.
 */
class Addresses : public QObject
{
    Q_OBJECT
    QML_ELEMENT
    QML_SINGLETON
    // Counts up when the contacts changed: what was asked before may have
    // another answer now.
    Q_PROPERTY(int revision READ revision NOTIFY revisionChanged)

public:
    static Addresses *instance();
    static Addresses *create(QQmlEngine *, QJSEngine *);

    // Up to `limit` entries matching the text: name, address, entry (as it
    // goes into a recipient field).
    Q_INVOKABLE QVariantList suggest(const QString &text, int limit = 6);
    // The part of a recipient field that is being written (after the last
    // comma), and the field with that part replaced by an entry.
    Q_INVOKABLE QString lastPart(const QString &field) const;
    Q_INVOKABLE QString withLastPart(const QString &field, const QString &entry) const;
    // Whether the address belongs to a contact.
    bool isContact(const QString &address);
    // Where the picture of the contact with this address is (for an Image:
    // the image provider of KPeople, which reads it in the main thread),
    // empty without one. Does not read the contacts: until read() has done
    // that, nobody has a picture.
    Q_INVOKABLE QString picture(const QString &address);
    // Reads the contacts when the application has time for it.
    Q_INVOKABLE void read();
    int revision() const
    {
        return m_revision;
    }

Q_SIGNALS:
    void revisionChanged();

private:
    explicit Addresses(QObject *parent = nullptr);
    void load();

    struct Contact {
        QString name;
        QString address;
        QString uri;
        // Whether the contact was asked for its picture, and has one.
        bool asked = false;
        bool picture = false;
    };
    KPeople::PersonsModel *m_model = nullptr;
    QList<Contact> m_contacts;
    QHash<QString, int> m_byAddress;
    bool m_stale = true;
    bool m_wanted = false;
    bool m_pending = false;
    int m_revision = 0;
};

}
