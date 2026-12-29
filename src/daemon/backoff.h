// SPDX-FileCopyrightText: 2026 masterxq
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <QtGlobal>

#include <algorithm>

namespace Postling
{

/*
 * How long a server that cannot be used is left alone while the system
 * sleeps: every try keeps the system awake for seconds. One failure may be
 * chance, the next window tries again; from then on the tries are half an hour
 * and then an hour apart.
 *
 * Times are seconds of a clock that also runs in the sleep.
 */
class Backoff
{
public:
    void failed(qint64 now)
    {
        ++m_failures;
        m_failedAt = now;
    }
    void reset()
    {
        m_failures = 0;
    }
    int failures() const
    {
        return m_failures;
    }
    // How long after the last failure the next try comes.
    int pauseS() const
    {
        return m_failures < 2 ? 0 : std::min(m_failures - 1, 2) * 30 * 60;
    }
    bool due(qint64 now) const
    {
        // A try ends some time after its window began, and the windows are
        // not exactly a quarter of an hour apart.
        return m_failures < 2 || now - m_failedAt >= pauseS() - SlackS;
    }

private:
    static constexpr int SlackS = 5 * 60;

    int m_failures = 0;
    qint64 m_failedAt = 0;
};

}
