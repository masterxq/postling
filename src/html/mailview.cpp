// SPDX-FileCopyrightText: 2026 masterxq
// SPDX-License-Identifier: GPL-3.0-or-later

#include "mailview.h"
#include "schema.h"

#include <QWebEngineUrlRequestInfo>
#include <QWebEngineUrlRequestInterceptor>

#include <atomic>

namespace Postling
{

class RemoteFilter : public QWebEngineUrlRequestInterceptor
{
    Q_OBJECT

public:
    using QWebEngineUrlRequestInterceptor::QWebEngineUrlRequestInterceptor;

    void interceptRequest(QWebEngineUrlRequestInfo &info) override
    {
        const QUrl url = info.requestUrl();
        const QString scheme = url.scheme();
        if (scheme == QLatin1String("data") || scheme == QLatin1String("about")) {
            return;
        }
        // Files: only the parts of messages (inline pictures).
        if (scheme == QLatin1String("file")) {
            if (!url.toLocalFile().startsWith(partsPath() + QLatin1Char('/'))) {
                info.block(true);
            }
            return;
        }
        const bool web = scheme == QLatin1String("https") || scheme == QLatin1String("http");
        // Never more than what a page is drawn with: nothing is sent,
        // nothing is navigated to.
        const auto type = info.resourceType();
        const bool passive = type == QWebEngineUrlRequestInfo::ResourceTypeImage || type == QWebEngineUrlRequestInfo::ResourceTypeStylesheet
            || type == QWebEngineUrlRequestInfo::ResourceTypeFontResource;
        if (web && passive && allow.load()) {
            return;
        }
        info.block(true);
        if (web && passive) {
            Q_EMIT blocked();
        }
    }

    std::atomic_bool allow = false;

Q_SIGNALS:
    void blocked();
};

MailView::MailView(QObject *parent)
    : QObject(parent)
    // Without a name: off the record, nothing is kept on disk.
    , m_profile(new QQuickWebEngineProfile(this))
    , m_filter(new RemoteFilter(this))
{
    m_profile->setHttpCacheType(QQuickWebEngineProfile::MemoryHttpCache);
    m_profile->setPersistentCookiesPolicy(QQuickWebEngineProfile::NoPersistentCookies);
    m_profile->setUrlRequestInterceptor(m_filter);
    connect(m_filter, &RemoteFilter::blocked, this, [this] {
        if (!m_blocked) {
            m_blocked = true;
            Q_EMIT blockedChanged();
        }
    }, Qt::QueuedConnection);
}

bool MailView::allowRemote() const
{
    return m_filter->allow.load();
}

void MailView::setAllowRemote(bool allow)
{
    if (m_filter->allow.load() == allow) {
        return;
    }
    m_filter->allow.store(allow);
    Q_EMIT allowRemoteChanged();
    if (allow && m_blocked) {
        m_blocked = false;
        Q_EMIT blockedChanged();
    }
}

void MailView::reset()
{
    if (m_blocked) {
        m_blocked = false;
        Q_EMIT blockedChanged();
    }
}

}

#include "mailview.moc"
#include "moc_mailview.cpp"
