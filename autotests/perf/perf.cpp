// SPDX-FileCopyrightText: 2026 masterxq
// SPDX-License-Identifier: GPL-3.0-or-later

/*
 * libpostling-perf.so: loaded into the installed application with
 * LD_PRELOAD, drives it through the steps of a user and measures each step
 * from the moment it is triggered to the first frame that shows its result
 * (QQuickWindow::frameSwapped of the first scene graph synchronisation after
 * the trigger), and further until the transition has settled.
 *
 * Environment:
 *   POSTLING_PERF=cold|steps|parts|eval
 *                              cold: start-up and every page opened for the
 *                              first time (one sample per process);
 *                              steps: every step repeated; parts: single
 *                              parts of the pages by themselves; eval: the
 *                              lines of POSTLING_PERF_EVAL (checks by hand)
 *   POSTLING_PERF_IDS=file     perf-ids.txt written by gendb.py
 *   POSTLING_PERF_REPS=n       repetitions per step (steps, default 7)
 *   POSTLING_PERF_OUT=file     raw samples, appended as TSV
 *   POSTLING_PERF_T0=ns        CLOCK_REALTIME of the launch (date +%s%N)
 *   POSTLING_PERF_ONLY=a,b     only these step groups (steps)
 *
 * It owns the service name on the session bus itself, so that the
 * application never reaches a real service: run it in a bus of its own
 * (dbus-run-session); it refuses to run if the name is taken.
 */

#include <QAbstractItemModel>
#include <QCoreApplication>
#include <QDBusConnection>
#include <QDBusConnectionInterface>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QGuiApplication>
#include <QKeyEvent>
#include <QMetaObject>
#include <QPointer>
#include <QQmlContext>
#include <QQmlEngine>
#include <QQmlExpression>
#include <QQuickItem>
#include <QQuickWindow>
#include <QTextStream>
#include <QTimer>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <functional>
#include <map>
#include <mutex>
#include <vector>

namespace
{

qint64 steadyNs()
{
    timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return qint64(ts.tv_sec) * 1000000000 + ts.tv_nsec;
}

qint64 realNs()
{
    timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    return qint64(ts.tv_sec) * 1000000000 + ts.tv_nsec;
}

double ms(qint64 ns)
{
    return double(ns) / 1e6;
}

// When the library was loaded: right after the dynamic linker, before main().
const qint64 g_loaded = steadyNs();
const qint64 g_loadedReal = realNs();
// Processes started by the application (the web engine's) do not get the
// module.
const int g_unset = unsetenv("LD_PRELOAD");
qint64 g_appCreated = 0;

// Frames: the time of every frameSwapped and the generation the GUI thread
// had published when that frame's scene graph was synchronised. The GUI
// thread is blocked during the synchronisation, so a frame of generation g
// shows everything done before g was published.
std::atomic<int> g_generation{0};
std::atomic<int> g_syncGeneration{0};
std::mutex g_frameLock;
std::vector<std::pair<qint64, int>> g_frames;

struct Sample {
    double call = 0; // trigger, synchronous part
    double first = 0; // to the first frame after the trigger
    double ready = 0; // to the first frame after the ready condition held
    double settle = 0; // to the last frame of the transition
    double worst = 0; // longest gap between frames from the trigger on
    int over16 = 0;
    int over33 = 0;
    bool timeout = false;
};

struct Series {
    std::vector<Sample> samples;
};

std::vector<std::string> g_order;
std::map<std::string, Series> g_results;
std::map<std::string, std::string> g_ids;
QFile *g_out = nullptr;
QString g_mode;

class Driver
{
public:
    explicit Driver(QQuickWindow *window)
        : m_window(window)
    {
        QObject::connect(window, &QQuickWindow::beforeSynchronizing, window, [] {
            g_syncGeneration.store(g_generation.load());
        }, Qt::DirectConnection);
        QObject::connect(window, &QQuickWindow::frameSwapped, window, [] {
            const qint64 t = steadyNs();
            std::lock_guard<std::mutex> lock(g_frameLock);
            g_frames.emplace_back(t, g_syncGeneration.load());
        }, Qt::DirectConnection);
    }

    QQuickWindow *window() const
    {
        return m_window;
    }

    QVariant js(const QString &code, bool quiet = false)
    {
        QQmlContext *context = qmlContext(m_window);
        QQmlExpression expression(context, m_window, code);
        const QVariant result = expression.evaluate();
        if (expression.hasError() && !quiet) {
            fprintf(stderr, "postling-perf: %s: %s\n", qPrintable(code), qPrintable(expression.error().toString()));
        }
        if (result.metaType() == QMetaType::fromType<QJSValue>()) {
            return result.value<QJSValue>().toVariant();
        }
        return result;
    }
    bool jsTrue(const QString &code)
    {
        return js(code, true).toBool();
    }
    QObject *jsObject(const QString &code)
    {
        return js(code).value<QObject *>();
    }

    // Runs the event loop until cond() holds or timeout ms passed.
    bool waitFor(const std::function<bool()> &cond, int timeout)
    {
        if (cond()) {
            return true;
        }
        QEventLoop loop;
        QTimer tick;
        QElapsedTimer clock;
        clock.start();
        bool ok = false;
        QObject::connect(&tick, &QTimer::timeout, &loop, [&] {
            if (cond()) {
                ok = true;
                loop.quit();
            } else if (clock.elapsed() > timeout) {
                loop.quit();
            }
        });
        tick.start(2);
        loop.exec();
        return ok;
    }

    void pause(int msecs)
    {
        QEventLoop loop;
        QTimer::singleShot(msecs, &loop, &QEventLoop::quit);
        loop.exec();
    }

    qint64 lastFrame()
    {
        std::lock_guard<std::mutex> lock(g_frameLock);
        return g_frames.empty() ? 0 : g_frames.back().first;
    }

    // Objects the script let go (deleteLater, pages destroyed by the page
    // stack): the script runs inside one event of the main loop, which would
    // otherwise keep them until it ends.
    static void flushDeletes()
    {
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    }

    // Waits until no frame came for quiet ms (at most limit ms).
    bool waitIdle(int quiet = 250, int limit = 3000)
    {
        flushDeletes();
        m_window->update();
        return waitFor([&] {
            const qint64 last = lastFrame();
            return last && steadyNs() - last > qint64(quiet) * 1000000;
        }, limit);
    }

    // The first frame of a generation >= gen, 0 if none yet.
    qint64 frameOf(int gen)
    {
        std::lock_guard<std::mutex> lock(g_frameLock);
        for (auto it = g_frames.rbegin(); it != g_frames.rend(); ++it) {
            if (it->second < gen) {
                auto next = it.base();
                return next == g_frames.end() ? 0 : next->first;
            }
        }
        return g_frames.empty() ? 0 : g_frames.front().first;
    }

    int publish()
    {
        const int gen = ++g_generation;
        m_window->update();
        return gen;
    }

    Sample measure(const std::string &name, const std::function<void()> &trigger, const std::function<bool()> &ready = nullptr,
                   int quiet = 250, int limit = 4000)
    {
        waitIdle();
        Sample s;
        const qint64 t0 = steadyNs();
        trigger();
        const qint64 t1 = steadyNs();
        s.call = ms(t1 - t0);
        const int gen = publish();
        qint64 first = 0;
        if (!waitFor([&] { return (first = frameOf(gen)) != 0; }, limit)) {
            s.timeout = true;
        }
        s.first = first ? ms(first - t0) : -1;
        qint64 readyFrame = first;
        if (ready) {
            QElapsedTimer clock;
            clock.start();
            if (waitFor(ready, limit)) {
                const int gen2 = publish();
                waitFor([&] { return (readyFrame = frameOf(gen2)) != 0; }, limit);
            } else {
                s.timeout = true;
                readyFrame = 0;
            }
        }
        s.ready = readyFrame ? ms(readyFrame - t0) : -1;
        // The transition: frames until none came for quiet ms (a
        // blinking cursor or a busy indicator never stops: 1.5 s at most).
        waitFor([&] {
            const qint64 last = lastFrame();
            return steadyNs() - last > qint64(quiet) * 1000000;
        }, 1500);
        std::vector<qint64> frames;
        {
            std::lock_guard<std::mutex> lock(g_frameLock);
            for (const auto &f : g_frames) {
                if (f.first >= t0) {
                    frames.push_back(f.first);
                }
            }
        }
        qint64 previous = t0;
        for (qint64 f : frames) {
            const double gap = ms(f - previous);
            s.worst = std::max(s.worst, gap);
            s.over16 += gap > 16.7;
            s.over33 += gap > 33.4;
            previous = f;
        }
        s.settle = frames.empty() ? -1 : ms(frames.back() - t0);
        record(name, s);
        return s;
    }

    static void record(const std::string &name, const Sample &s)
    {
        if (!g_results.count(name)) {
            g_order.push_back(name);
        }
        g_results[name].samples.push_back(s);
        fprintf(stderr, "postling-perf: %-34s call %7.1f  first %7.1f  ready %7.1f  settle %7.1f  worst %6.1f%s\n", name.c_str(), s.call, s.first,
                s.ready, s.settle, s.worst, s.timeout ? "  TIMEOUT" : "");
        if (g_out) {
            QTextStream(g_out) << g_mode << '\t' << QString::fromStdString(name) << '\t' << s.call << '\t' << s.first << '\t' << s.ready << '\t'
                               << s.settle << '\t' << s.worst << '\t' << s.over16 << '\t' << s.over33 << '\t' << int(s.timeout) << '\n';
            g_out->flush();
        }
    }

    // Typing into an item that has the focus, as the keyboard does.
    void key(QObject *target, QChar c)
    {
        const int code = c.isLetter() ? Qt::Key_A + (c.toUpper().unicode() - 'A') : int(c.unicode());
        QKeyEvent press(QEvent::KeyPress, code, Qt::NoModifier, QString(c));
        QKeyEvent release(QEvent::KeyRelease, code, Qt::NoModifier, QString(c));
        QCoreApplication::sendEvent(target, &press);
        QCoreApplication::sendEvent(target, &release);
    }

    // A dialog has finished opening.
    bool popupOpened()
    {
        const auto all = m_window->findChildren<QObject *>();
        for (QObject *o : all) {
            if (o->inherits("QQuickPopup") && !o->inherits("QQuickDrawer") && o->property("opened").toBool()) {
                return true;
            }
        }
        return false;
    }

    // Closes every open popup (dialogs, drawers excepted).
    void closePopups()
    {
        const auto all = m_window->findChildren<QObject *>();
        for (QObject *o : all) {
            if (o->inherits("QQuickPopup") && !o->inherits("QQuickDrawer") && o->property("opened").toBool()) {
                QMetaObject::invokeMethod(o, "close");
            }
        }
        waitFor([&] {
            for (QObject *o : m_window->findChildren<QObject *>()) {
                if (o->inherits("QQuickPopup") && !o->inherits("QQuickDrawer") && o->property("visible").toBool()) {
                    return false;
                }
            }
            return true;
        }, 2000);
    }

    // The first item below root for which match() holds.
    static QQuickItem *findItem(QQuickItem *root, const std::function<bool(QQuickItem *)> &match)
    {
        if (!root) {
            return nullptr;
        }
        if (match(root)) {
            return root;
        }
        const auto children = root->childItems();
        for (QQuickItem *child : children) {
            if (QQuickItem *found = findItem(child, match)) {
                return found;
            }
        }
        return nullptr;
    }

    void popToList()
    {
        js(QStringLiteral("while (pageStack.depth > 1) pageStack.pop()"));
        waitFor([&] { return jsTrue(QStringLiteral("pageStack.depth === 1")); }, 2000);
        waitIdle();
    }

private:
    QQuickWindow *m_window;
};

QString id(const char *key)
{
    return QString::fromStdString(g_ids[key]);
}
QStringList ids(const char *key)
{
    return id(key).split(QLatin1Char(','), Qt::SkipEmptyParts);
}

bool wanted(const char *group)
{
    const QString only = qEnvironmentVariable("POSTLING_PERF_ONLY");
    return only.isEmpty() || only.split(QLatin1Char(',')).contains(QLatin1String(group));
}

const QString List = QStringLiteral("pageStack.get(0)");
const QString ListReady = QStringLiteral("pageStack.depth === 1 && pageStack.get(0).flickable.count > 0 && pageStack.get(0).flickable.itemAtIndex(0) !== null");
const QString HtmlReady = QStringLiteral(
    "pageStack.currentItem.htmlView !== null && !pageStack.currentItem.htmlView.loading && pageStack.currentItem.htmlView.loadProgress === 100");

void openFolder(Driver &d, const QString &folder)
{
    d.js(QStringLiteral("openFolder(%1)").arg(folder));
}

// Start-up and everything opened for the first time in this process.
void runCold(Driver &d, qint64 firstFrame)
{
    const qint64 t0env = qEnvironmentVariableIsSet("POSTLING_PERF_T0") ? qEnvironmentVariable("POSTLING_PERF_T0").toLongLong() : 0;
    // CLOCK_REALTIME of the launch -> steady time
    const qint64 launch = t0env ? g_loaded - (g_loadedReal - t0env) : g_loaded;
    Sample start;
    start.call = ms(g_appCreated - launch); // up to QGuiApplication
    start.first = ms(firstFrame - launch); // first frame
    d.waitFor([&] { return d.jsTrue(ListReady); }, 10000);
    const int gen = d.publish();
    qint64 listFrame = 0;
    d.waitFor([&] { return (listFrame = d.frameOf(gen)) != 0; }, 5000);
    start.ready = ms(listFrame - launch); // list with rows shown
    d.waitIdle();
    start.settle = ms(d.lastFrame() - launch);
    Driver::record("Kaltstart (ab Start, ready=Liste)", start);
    Sample linked;
    linked.call = ms(g_loaded - launch);
    Driver::record("  davon bis main (Linker)", linked);

    const QString plain = ids("plain").value(0);
    const QString html = ids("html").value(0);
    d.measure("1. Mail öffnen (Text)", [&] { d.js(QStringLiteral("openMessage(%1, %2.model)").arg(plain, List)); });
    d.measure("1. Zurück zur Liste", [&] { d.js(QStringLiteral("pageStack.pop()")); });
    d.measure("1. Mail öffnen (HTML, Engine kalt)", [&] { d.js(QStringLiteral("openMessage(%1, %2.model)").arg(html, List)); },
              [&] { return d.jsTrue(HtmlReady); }, 250, 20000);
    d.measure("1. Zurück von HTML", [&] { d.js(QStringLiteral("pageStack.pop()")); });
    d.measure("1. Seitenleiste öffnen", [&] { d.js(QStringLiteral("globalDrawer.open()")); },
              [&] { return d.jsTrue(QStringLiteral("globalDrawer.position >= 1")); });
    d.js(QStringLiteral("globalDrawer.close()"));
    d.waitFor([&] { return d.jsTrue(QStringLiteral("globalDrawer.position <= 0")); }, 3000);
    d.measure("1. Schreiben (neu)", [&] { d.js(QStringLiteral("compose('new', 0, '')")); });
    d.popToList();
    d.measure("1. Einstellungen", [&] { d.js(QStringLiteral("pageStack.push(settingsPage)")); });
    d.measure("1. Kontoseite", [&] {
        d.js(QStringLiteral("pageStack.push(accountPage, {accountId: %1, email: '%2', koaId: '%3'})").arg(id("account"), id("account_email"), id("account_koa")));
    });
    d.popToList();
    d.measure("1. Ordnerauswahl-Dialog", [&] { d.js(QStringLiteral("%1.moveAsk([%2], %3)").arg(List, plain, id("inbox"))); },
              [&] { return d.popupOpened(); });
    d.closePopups();
}

void runSteps(Driver &d)
{
    const int reps = qMax(1, qEnvironmentVariableIntValue("POSTLING_PERF_REPS") ? qEnvironmentVariableIntValue("POSTLING_PERF_REPS") : 7);
    const QStringList plain = ids("plain");
    const QStringList html = ids("html");
    const QString inbox = id("inbox");
    d.waitFor([&] { return d.jsTrue(ListReady); }, 10000);
    d.waitIdle();

    // Warm-up: every page once, so that the repeated steps do not count
    // first-time costs (those are measured by the cold run).
    d.js(QStringLiteral("openMessage(%1, %2.model)").arg(plain.value(0), List));
    d.waitIdle();
    QPointer<QObject> page = d.jsObject(QStringLiteral("pageStack.currentItem"));
    d.popToList();
    d.pause(300);
    Driver::flushDeletes();
    fprintf(stderr, "postling-perf: a popped page is %s\n", page ? "still alive (leak in the measurement!)" : "destroyed");
    d.js(QStringLiteral("openMessage(%1, %2.model)").arg(html.value(0), List));
    d.waitFor([&] { return d.jsTrue(HtmlReady); }, 20000);
    d.popToList();
    d.js(QStringLiteral("compose('reply', %1, '')").arg(plain.value(0)));
    d.popToList();
    d.js(QStringLiteral("pageStack.push(settingsPage)"));
    d.popToList();

    if (wanted("folder")) {
        for (int i = 0; i < reps; ++i) {
            d.measure("Ordnerwechsel → kleiner Ordner", [&] { openFolder(d, id("small")); }, [&] { return d.jsTrue(ListReady); });
            d.measure("Ordnerwechsel → Posteingang 50k", [&] { openFolder(d, inbox); }, [&] { return d.jsTrue(ListReady); });
            d.measure("Ordnerwechsel → Liste (Threads)", [&] { openFolder(d, id("list")); }, [&] { return d.jsTrue(ListReady); });
            d.measure("Ordnerwechsel → Alle Posteingänge", [&] { openFolder(d, QStringLiteral("0")); }, [&] { return d.jsTrue(ListReady); });
            openFolder(d, inbox);
            d.waitIdle();
        }
    }
    if (wanted("drawer")) {
        for (int i = 0; i < reps; ++i) {
            d.measure("Seitenleiste öffnen", [&] { d.js(QStringLiteral("globalDrawer.open()")); },
                      [&] { return d.jsTrue(QStringLiteral("globalDrawer.position >= 1")); });
            d.measure("Seitenleiste schließen", [&] { d.js(QStringLiteral("globalDrawer.close()")); },
                      [&] { return d.jsTrue(QStringLiteral("globalDrawer.position <= 0")); });
        }
    }
    if (wanted("message")) {
        for (int i = 0; i < reps; ++i) {
            const QString m = plain.value(i % plain.size());
            d.measure("Mail öffnen (Text)", [&] { d.js(QStringLiteral("openMessage(%1, %2.model)").arg(m, List)); });
            d.measure("Zurück zur Liste", [&] { d.js(QStringLiteral("pageStack.pop()")); });
        }
        for (int i = 0; i < reps; ++i) {
            const QString m = html.value(i % html.size());
            d.measure("Mail öffnen (HTML, wiederholt)", [&] { d.js(QStringLiteral("openMessage(%1, %2.model)").arg(m, List)); },
                      [&] { return d.jsTrue(HtmlReady); }, 250, 10000);
            d.measure("Zurück von HTML", [&] { d.js(QStringLiteral("pageStack.pop()")); });
        }
        if (!id("attachments").isEmpty()) {
            for (int i = 0; i < reps; ++i) {
                const QString m = ids("attachments").value(i % ids("attachments").size());
                d.measure("Mail öffnen (mit Anhängen)", [&] { d.js(QStringLiteral("openMessage(%1, %2.model)").arg(m, List)); });
                d.popToList();
            }
        }
    }
    if (wanted("thread")) {
        for (int i = 0; i < reps; ++i) {
            d.measure("Unterhaltung öffnen (groß)", [&] { d.js(QStringLiteral("openThread(%1, 'Thread')").arg(id("thread"))); },
                      [&] { return d.jsTrue(QStringLiteral("pageStack.depth === 2 && pageStack.currentItem.model.count > 0")); });
            d.measure("Zurück aus Unterhaltung", [&] { d.js(QStringLiteral("pageStack.pop()")); });
            if (!id("thread2").isEmpty()) {
                d.measure("Unterhaltung öffnen (klein)", [&] { d.js(QStringLiteral("openThread(%1, 'Thread')").arg(id("thread2"))); },
                          [&] { return d.jsTrue(QStringLiteral("pageStack.depth === 2 && pageStack.currentItem.model.count > 0")); });
                d.popToList();
            }
        }
    }
    if (wanted("search")) {
        const QStringList words = {QStringLiteral("termin"), QStringLiteral("rechnung"), QStringLiteral("kernel"), QStringLiteral("bericht"),
                                   QStringLiteral("kamera"), QStringLiteral("server"), QStringLiteral("angebot")};
        for (int i = 0; i < reps; ++i) {
            d.measure("Suche öffnen", [&] {
                d.js(QStringLiteral("%1.searching = true; %1.header.contentItem.forceActiveFocus()").arg(List));
            });
            QObject *field = d.jsObject(QStringLiteral("%1.header.contentItem").arg(List));
            const QString word = words.value(i % words.size());
            for (int k = 0; k + 1 < word.size(); ++k) {
                const std::string name = k == 0 ? "Suche Taste 1 (1 Zeichen)" : k == 1 ? "Suche Taste 2" : "Suche Taste 3+";
                d.measure(name, [&] { d.key(field, word.at(k)); }, nullptr, 120);
            }
            // The last key, until the list shows what was searched for (a
            // delayed search included)
            d.measure("Suche letzte Taste → Ergebnis", [&] { d.key(field, word.back()); },
                      [&] { return d.js(QStringLiteral("%1.model.search").arg(List), true).toString() == word; }, 120);
            d.measure("Suche beenden", [&] { d.js(QStringLiteral("%1.endSearch()").arg(List)); });
        }
    }
    if (wanted("select")) {
        for (int i = 0; i < reps; ++i) {
            d.measure("Auswahlmodus an", [&] {
                d.js(QStringLiteral("%1.model.toggleSelected(%1.flickable.itemAtIndex(%2).messageId)").arg(List).arg(i % 5));
            });
            d.measure("Auswahlmodus aus", [&] { d.js(QStringLiteral("%1.model.clearSelection()").arg(List)); });
        }
    }
    if (wanted("compose")) {
        for (int i = 0; i < reps; ++i) {
            d.measure("Schreiben (neu)", [&] { d.js(QStringLiteral("compose('new', 0, '')")); });
            d.popToList();
            d.measure("Schreiben (Antwort)", [&] { d.js(QStringLiteral("compose('reply', %1, '')").arg(plain.value(i % plain.size()))); });
            d.popToList();
        }
        // Typing an address: every key asks Addresses::suggest
        const QStringList names = {QStringLiteral("anna"), QStringLiteral("muel"), QStringLiteral("stef"), QStringLiteral("kla")};
        for (int i = 0; i < reps; ++i) {
            d.js(QStringLiteral("compose('new', 0, '')"));
            d.waitIdle();
            auto *pageItem = qobject_cast<QQuickItem *>(d.jsObject(QStringLiteral("pageStack.currentItem")));
            QQuickItem *to = Driver::findItem(pageItem, [](QQuickItem *item) {
                return item->inherits("QQuickTextInput") && (item->property("inputMethodHints").toInt() & Qt::ImhEmailCharactersOnly);
            });
            if (!to) {
                fprintf(stderr, "postling-perf: no address field found\n");
                break;
            }
            QMetaObject::invokeMethod(to, "forceActiveFocus");
            const QString name = names.value(i % names.size());
            for (int k = 0; k < name.size(); ++k) {
                d.measure(k == 0 ? "Adresse tippen, Taste 1" : "Adresse tippen, Taste 2+ (suggest)", [&] { d.key(to, name.at(k)); }, nullptr, 120);
            }
            d.closePopups();
            d.popToList();
        }
    }
    if (wanted("settings")) {
        for (int i = 0; i < reps; ++i) {
            d.measure("Einstellungen", [&] { d.js(QStringLiteral("pageStack.push(settingsPage)")); });
            d.measure("Kontoseite", [&] {
                d.js(QStringLiteral("pageStack.push(accountPage, {accountId: %1, email: '%2', koaId: '%3'})").arg(id("account"), id("account_email"), id("account_koa")));
            });
            d.popToList();
        }
    }
    if (wanted("picker")) {
        for (int i = 0; i < reps; ++i) {
            d.measure("Ordnerauswahl-Dialog", [&] { d.js(QStringLiteral("%1.moveAsk([%2], %3)").arg(List, plain.value(0), inbox)); },
                      [&] { return d.popupOpened(); });
            d.closePopups();
        }
    }
    if (wanted("sync")) {
        // What the service's signals cost while the list shows 100 rows
        openFolder(d, id("small"));
        d.waitIdle();
        openFolder(d, inbox);
        d.waitIdle();
        for (int i = 0; i < reps; ++i) {
            d.measure("Signal FolderChanged (100 Zeilen)", [&] { d.js(QStringLiteral("Backend.folderChanged(%1)").arg(inbox)); });
            d.measure("Signal AccountsChanged (Sync an/aus)", [&] { d.js(QStringLiteral("Backend.accountsChanged()")); });
            d.measure("Signal FoldersChanged (Ordnerliste)", [&] { d.js(QStringLiteral("Backend.foldersChanged(1)")); });
        }
    }
    if (wanted("scroll")) {
        // Steady fast scrolling through the inbox, as a series of flings:
        // contentY follows the clock at a constant speed.
        openFolder(d, id("small"));
        d.waitIdle();
        openFolder(d, inbox);
        d.waitIdle();
        QObject *flick = d.jsObject(QStringLiteral("%1.flickable").arg(List));
        auto *model = d.jsObject(QStringLiteral("%1.model").arg(List));
        const double speed = qEnvironmentVariableIntValue("POSTLING_PERF_SCROLL_SPEED") ? qEnvironmentVariableIntValue("POSTLING_PERF_SCROLL_SPEED") : 6000;
        const int seconds = 8;
        const int before = model->property("count").toInt();
        Sample s;
        const qint64 t0 = steadyNs();
        double y0 = flick->property("contentY").toDouble();
        auto conn = QObject::connect(d.window(), &QQuickWindow::afterAnimating, flick, [&] {
            const double t = ms(steadyNs() - t0) / 1000.0;
            const double target = y0 + speed * t;
            const double maxY = flick->property("contentHeight").toDouble() - flick->property("height").toDouble() + flick->property("originY").toDouble();
            flick->setProperty("contentY", std::min(target, std::max(maxY, 0.0)));
            d.window()->update();
        });
        d.window()->update();
        d.pause(seconds * 1000);
        QObject::disconnect(conn);
        std::vector<qint64> frames;
        {
            std::lock_guard<std::mutex> lock(g_frameLock);
            for (const auto &f : g_frames) {
                if (f.first >= t0) {
                    frames.push_back(f.first);
                }
            }
        }
        qint64 previous = t0;
        std::vector<double> gaps;
        for (qint64 f : frames) {
            gaps.push_back(ms(f - previous));
            previous = f;
        }
        for (double g : gaps) {
            s.worst = std::max(s.worst, g);
            s.over16 += g > 16.7;
            s.over33 += g > 33.4;
        }
        std::sort(gaps.begin(), gaps.end());
        s.call = frames.size() / double(seconds); // frames per second
        s.first = gaps.empty() ? 0 : gaps[gaps.size() / 2]; // median frame time
        s.ready = gaps.empty() ? 0 : gaps[size_t(gaps.size() * 0.95)]; // 95th percentile
        s.settle = model->property("count").toInt() - before; // rows fetched
        Driver::record("Scrollen 6000 px/s, 8 s", s);
        fprintf(stderr, "postling-perf: scroll: %zu frames, %d -> %d rows, contentY %.0f\n", frames.size(), before, model->property("count").toInt(),
                flick->property("contentY").toDouble());

        // fetchMore by itself, at growing depth: the cost of OFFSET
        auto *items = qobject_cast<QAbstractItemModel *>(model);
        for (int depth : {1000, 2000, 5000, 10000}) {
            while (items->rowCount() < depth - 100 && items->canFetchMore({})) {
                items->fetchMore({});
            }
            for (int i = 0; i < 3 && items->canFetchMore({}); ++i) {
                Sample f;
                const qint64 a = steadyNs();
                items->fetchMore({});
                f.call = ms(steadyNs() - a);
                Driver::record("fetchMore bei Zeile " + std::to_string(depth), f);
            }
        }
        d.waitIdle();
        // A change from the service when many rows are loaded
        for (int i = 0; i < 3; ++i) {
            d.measure("Signal FolderChanged (" + std::to_string(items->rowCount()) + " Zeilen)",
                      [&] { d.js(QStringLiteral("Backend.folderChanged(%1)").arg(inbox)); });
        }
    }
}

// What the parts of the pages cost by themselves: each created (and
// destroyed) on its own, outside the page stack; then pages with and
// without actions pushed, for the cost of the page's tool bar.
void runParts(Driver &d)
{
    const int reps = qMax(2, qEnvironmentVariableIntValue("POSTLING_PERF_REPS") ? qEnvironmentVariableIntValue("POSTLING_PERF_REPS") : 7);
    d.waitFor([&] { return d.jsTrue(ListReady); }, 10000);
    d.waitIdle();
    const QString plain = ids("plain").value(0);
    const QString qrc = QStringLiteral("qrc:/qt/qml/io/github/masterxq/postling/");
    struct Part {
        const char *name;
        QString create; // JS expression giving the object
    };
    const QString delegateProps = QStringLiteral(
        "{width: 400, messageId: 1, subject: 'Betreff einer Nachricht', sender: 'Anna Müller', preview: 'Der Anfang des Textes der Nachricht, so lang wie zwei Zeilen werden.',"
        " dateText: '12:30', unread: true, starred: false, answered: false, forwarded: false, attachments: 0, folderId: 1, folderName: 'INBOX',"
        " thread: 1, threadCount: 1, selected: false}");
    const QList<Part> parts = {
        {"FolderModel {} (C++ + SQL)", QStringLiteral("Qt.createQmlObject('import io.github.masterxq.postling; FolderModel {}', root)")},
        {"FolderPicker (Dialog + FolderModel)", QStringLiteral("Qt.createComponent('%1FolderPicker.qml').createObject(root.contentItem)").arg(qrc)},
        {"Kirigami.PromptDialog", QStringLiteral("Qt.createQmlObject('import org.kde.kirigami as K; K.PromptDialog { title: \"x\"; standardButtons: K.Dialog.Ok | K.Dialog.Cancel }', root.contentItem)")},
        {"QtQuick.Dialogs FileDialog", QStringLiteral("Qt.createQmlObject('import QtQuick.Dialogs; FileDialog {}', root.contentItem)")},
        {"Message {} (C++ load)", QStringLiteral("Qt.createQmlObject('import io.github.masterxq.postling; Message { messageId: %1 }', root)").arg(plain)},
        {"MessageDelegate (eine Zeile)", QStringLiteral("Qt.createComponent('%1MessageDelegate.qml').createObject(root.contentItem, %2)").arg(qrc, delegateProps)},
        {"Kirigami.Page (leer)", QStringLiteral("Qt.createQmlObject('import org.kde.kirigami as K; K.Page {}', root.contentItem)")},
        {"MessagePage (ohne Stapel)", QStringLiteral("Qt.createComponent('%1MessagePage.qml').createObject(root.contentItem, {messageId: %2})").arg(qrc, plain)},
        {"MessageListPage Thread (ohne Stapel)", QStringLiteral("Qt.createComponent('%1MessageListPage.qml').createObject(root.contentItem, {thread: %2})").arg(qrc, id("thread"))},
        {"ComposePage neu (ohne Stapel)", QStringLiteral("Qt.createComponent('%1ComposePage.qml').createObject(root.contentItem, {mode: 'new', folder: %2})").arg(qrc, id("inbox"))},
        {"SettingsPage (ohne Stapel)", QStringLiteral("Qt.createComponent('%1SettingsPage.qml').createObject(root.contentItem)").arg(qrc)},
        {"AccountPage (ohne Stapel)", QStringLiteral("Qt.createComponent('%1AccountPage.qml').createObject(root.contentItem, {accountId: %2, email: '%3', koaId: '%4'})")
                                          .arg(qrc, id("account"), id("account_email"), id("account_koa"))},
        {"Backend.storageText (Teilordner durchlaufen)", QStringLiteral("Backend.storageText")},
        {"Kirigami.Icon", QStringLiteral("Qt.createQmlObject('import org.kde.kirigami as K; K.Icon { source: \"mail-attachment\"; width: 16; height: 16 }', root.contentItem)")},
        {"Kirigami.Icon (unsichtbar)", QStringLiteral("Qt.createQmlObject('import org.kde.kirigami as K; K.Icon { source: \"mail-attachment\"; visible: false }', root.contentItem)")},
        {"Components.Avatar", QStringLiteral("Qt.createQmlObject('import org.kde.kirigamiaddons.components as C; C.Avatar { name: \"Anna Müller\"; width: 48; height: 48 }', root.contentItem)")},
        {"QQC2.Label", QStringLiteral("Qt.createQmlObject('import QtQuick.Controls as Q; Q.Label { text: \"Betreff einer Nachricht\" }', root.contentItem)")},
        {"QQC2.SwipeDelegate (leer)", QStringLiteral("Qt.createQmlObject('import QtQuick.Controls as Q; Q.SwipeDelegate { width: 400 }', root.contentItem)")},
        {"QQC2.ItemDelegate (leer)", QStringLiteral("Qt.createQmlObject('import QtQuick.Controls as Q; Q.ItemDelegate { width: 400 }', root.contentItem)")},
        {"Kirigami.InlineMessage (unsichtbar)", QStringLiteral("Qt.createQmlObject('import org.kde.kirigami as K; K.InlineMessage { visible: false; text: \"x\" }', root.contentItem)")},
        {"FormCard.FormSwitchDelegate", QStringLiteral("Qt.createQmlObject('import org.kde.kirigamiaddons.formcard as F; F.FormSwitchDelegate { text: \"x\" }', root.contentItem)")},
        {"FormCard.FormComboBoxDelegate", QStringLiteral("Qt.createQmlObject('import org.kde.kirigamiaddons.formcard as F; F.FormComboBoxDelegate { text: \"x\"; model: [\"a\", \"b\", \"c\"] }', root.contentItem)")},
        {"FormCard.FormDateTimeDelegate", QStringLiteral("Qt.createQmlObject('import org.kde.kirigamiaddons.formcard as F; F.FormDateTimeDelegate { dateTimeDisplay: F.FormDateTimeDelegate.DateTimeDisplay.Time }', root.contentItem)")},
    };
    for (const Part &part : parts) {
        const QString create = part.create;
        for (int i = 0; i < reps; ++i) {
            Sample s;
            const qint64 a = steadyNs();
            QObject *object = d.js(create).value<QObject *>();
            s.call = ms(steadyNs() - a);
            if (object) {
                object->deleteLater();
            }
            d.waitIdle(100, 1000);
            Driver::record(std::string(i == 0 ? "1. " : "") + part.name, s);
        }
    }
    // The tool bar the page stack builds for a page's actions
    const QString actions = QStringLiteral(
        "actions: [K.Action { icon.name: 'edit-delete'; text: 'a'; displayHint: K.DisplayHint.IconOnly }, K.Action { icon.name: 'archive-insert'; text: 'b'; displayHint: K.DisplayHint.IconOnly },"
        " K.Action { icon.name: 'mail-mark-unread'; text: 'c'; displayHint: K.DisplayHint.IconOnly }, K.Action { text: 'd'; displayHint: K.DisplayHint.AlwaysHide },"
        " K.Action { text: 'e'; displayHint: K.DisplayHint.AlwaysHide }, K.Action { text: 'f'; displayHint: K.DisplayHint.AlwaysHide },"
        " K.Action { text: 'g'; displayHint: K.DisplayHint.AlwaysHide }, K.Action { text: 'h'; displayHint: K.DisplayHint.AlwaysHide },"
        " K.Action { text: 'i'; displayHint: K.DisplayHint.AlwaysHide }, K.Action { text: 'j'; displayHint: K.DisplayHint.AlwaysHide },"
        " K.Action { text: 'k'; displayHint: K.DisplayHint.AlwaysHide }]");
    const QString actions3 = QStringLiteral(
        "actions: [K.Action { icon.name: 'edit-delete'; text: 'a'; displayHint: K.DisplayHint.IconOnly }, K.Action { icon.name: 'archive-insert'; text: 'b'; displayHint: K.DisplayHint.IconOnly },"
        " K.Action { icon.name: 'mail-mark-unread'; text: 'c'; displayHint: K.DisplayHint.IconOnly }]");
    for (int i = 0; i < reps; ++i) {
        d.measure("push: Kirigami.Page leer", [&] {
            d.js(QStringLiteral("pageStack.push(Qt.createQmlObject('import org.kde.kirigami as K; K.Page { title: \"x\" }', root))"));
        });
        d.popToList();
        d.measure("push: Kirigami.Page + 3 Aktionen", [&] {
            d.js(QStringLiteral("pageStack.push(Qt.createQmlObject(\"import org.kde.kirigami as K; K.Page { title: 'x'; %1 }\", root))").arg(actions3));
        });
        d.popToList();
        d.measure("push: Kirigami.Page + 11 unsichtbare Aktionen", [&] {
            d.js(QStringLiteral("pageStack.push(Qt.createQmlObject(\"import org.kde.kirigami as K; K.Page { title: 'x'; %1 }\", root))")
                     .arg(QString(actions).replace(QLatin1String("text: '"), QLatin1String("visible: false; text: '"))));
        });
        d.popToList();
        d.measure("push: Kirigami.Page + 11 Aktionen", [&] {
            d.js(QStringLiteral("pageStack.push(Qt.createQmlObject(\"import org.kde.kirigami as K; K.Page { title: 'x'; %1 }\", root))").arg(actions));
        });
        d.popToList();
    }
}

// For checks by hand: every line of POSTLING_PERF_EVAL is evaluated in the
// scope of Main.qml, then the window may settle; "wait <ms>" waits,
// "popup" tells whether a dialog or menu is open, "close" closes them,
// "frames" counts the frames since the previous line began.
void runEval(Driver &d)
{
    d.waitFor([&] { return d.jsTrue(ListReady); }, 10000);
    d.waitIdle();
    QFile f(qEnvironmentVariable("POSTLING_PERF_EVAL"));
    if (!f.open(QIODevice::ReadOnly)) {
        fprintf(stderr, "postling-perf: POSTLING_PERF_EVAL not readable\n");
        return;
    }
    qint64 lineStart = steadyNs();
    while (!f.atEnd()) {
        const QString line = QString::fromUtf8(f.readLine()).trimmed();
        if (line.isEmpty() || line.startsWith(QLatin1Char('#'))) {
            continue;
        }
        if (line.startsWith(QLatin1String("wait "))) {
            d.pause(line.mid(5).toInt());
            continue;
        }
        if (line == QLatin1String("popup")) {
            d.waitFor([&] { return d.popupOpened(); }, 1500);
            fprintf(stderr, "postling-perf: eval popup: %s\n", d.popupOpened() ? "open" : "none");
            continue;
        }
        if (line == QLatin1String("close")) {
            d.closePopups();
            continue;
        }
        if (line == QLatin1String("frames")) {
            // The frames since the previous line began: how long it moved
            std::lock_guard<std::mutex> lock(g_frameLock);
            int n = 0;
            qint64 last = 0;
            for (const auto &frame : g_frames) {
                if (frame.first >= lineStart) {
                    ++n;
                    last = frame.first;
                }
            }
            fprintf(stderr, "postling-perf: eval frames: %d, the last %.1f ms after the line began\n", n, n ? ms(last - lineStart) : 0.0);
            continue;
        }
        lineStart = steadyNs();
        const qint64 a = steadyNs();
        const QVariant result = d.js(line);
        fprintf(stderr, "postling-perf: eval %.1f ms: %s -> %s\n", ms(steadyNs() - a), qPrintable(line), qPrintable(result.toString()));
        d.waitIdle(150, 2000);
    }
}

double median(std::vector<double> v)
{
    if (v.empty()) {
        return 0;
    }
    std::sort(v.begin(), v.end());
    return v.size() % 2 ? v[v.size() / 2] : (v[v.size() / 2 - 1] + v[v.size() / 2]) / 2;
}

void summary()
{
    printf("\n## postling-perf %s (ms; median / max over n)\n\n", qPrintable(g_mode));
    printf("| Schritt | n | Aufruf (GUI blockiert) | erstes Bild | fertig | Übergang Ende | längste Lücke | Bilder >33 ms |\n");
    printf("|---|---|---|---|---|---|---|---|\n");
    for (const std::string &name : g_order) {
        const auto &samples = g_results[name].samples;
        auto col = [&](auto get) {
            std::vector<double> v;
            for (const Sample &s : samples) {
                v.push_back(get(s));
            }
            const double mx = *std::max_element(v.begin(), v.end());
            char buf[64];
            snprintf(buf, sizeof buf, "%.1f / %.1f", median(v), mx);
            return std::string(buf);
        };
        int over33 = 0, timeouts = 0;
        for (const Sample &s : samples) {
            over33 += s.over33;
            timeouts += s.timeout;
        }
        printf("| %s | %zu | %s | %s | %s | %s | %s | %d%s |\n", name.c_str(), samples.size(), col([](const Sample &s) { return s.call; }).c_str(),
               col([](const Sample &s) { return s.first; }).c_str(), col([](const Sample &s) { return s.ready; }).c_str(),
               col([](const Sample &s) { return s.settle; }).c_str(), col([](const Sample &s) { return s.worst; }).c_str(), over33,
               timeouts ? " (Zeitüberschreitung!)" : "");
    }
    fflush(stdout);
}

void loadIds()
{
    QFile f(qEnvironmentVariable("POSTLING_PERF_IDS"));
    if (!f.open(QIODevice::ReadOnly)) {
        fprintf(stderr, "postling-perf: POSTLING_PERF_IDS not readable\n");
        return;
    }
    while (!f.atEnd()) {
        const QString line = QString::fromUtf8(f.readLine()).trimmed();
        const int eq = line.indexOf(QLatin1Char('='));
        if (eq > 0) {
            g_ids[line.left(eq).toStdString()] = line.mid(eq + 1).toStdString();
        }
    }
}

void start()
{
    g_mode = qEnvironmentVariable("POSTLING_PERF");
    if (g_mode.isEmpty() || !QCoreApplication::applicationFilePath().endsWith(QLatin1String("/postling"))) {
        return;
    }
    g_appCreated = steadyNs();
    // The service name: ours, so that nothing reaches a real service.
    QDBusConnection bus = QDBusConnection::sessionBus();
    if (!bus.isConnected() || !bus.registerService(QStringLiteral("io.github.masterxq.Postling1"))) {
        fprintf(stderr, "postling-perf: the service name is taken or there is no bus; run in dbus-run-session\n");
        std::_Exit(3);
    }
    loadIds();
    if (qEnvironmentVariableIsSet("POSTLING_PERF_OUT")) {
        g_out = new QFile(qEnvironmentVariable("POSTLING_PERF_OUT"));
        g_out->open(QIODevice::Append | QIODevice::Text);
    }
    // Runs when the event loop has started: the window exists by then.
    QTimer::singleShot(0, [] {
        QQuickWindow *window = nullptr;
        for (QWindow *w : QGuiApplication::topLevelWindows()) {
            if ((window = qobject_cast<QQuickWindow *>(w))) {
                break;
            }
        }
        if (!window) {
            fprintf(stderr, "postling-perf: no window\n");
            std::_Exit(4);
        }
        auto *driver = new Driver(window);
        // The first frame may already have been shown before this ran:
        // frames are collected from here on, so take the first one we see.
        driver->waitFor([] {
            std::lock_guard<std::mutex> lock(g_frameLock);
            return !g_frames.empty();
        }, 10000);
        const qint64 firstFrame = g_frames.empty() ? 0 : g_frames.front().first;
        fprintf(stderr, "postling-perf: %s, graphics api %d, QSG_RENDER_LOOP=%s\n", qPrintable(g_mode), int(window->rendererInterface()->graphicsApi()),
                qgetenv("QSG_RENDER_LOOP").constData());
        if (g_mode == QLatin1String("cold")) {
            runCold(*driver, firstFrame);
        } else if (g_mode == QLatin1String("parts")) {
            runParts(*driver);
        } else if (g_mode == QLatin1String("eval")) {
            runEval(*driver);
        } else {
            runSteps(*driver);
        }
        summary();
        QCoreApplication::exit(0);
    });
}

}

Q_COREAPP_STARTUP_FUNCTION(start)
