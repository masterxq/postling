// SPDX-FileCopyrightText: 2026 masterxq
// SPDX-License-Identifier: GPL-3.0-or-later

#include "addresses.h"
#include "schema.h"

#include <KAboutData>
#include <KDBusService>
#include <KLocalizedContext>
#include <KLocalizedString>

#include <QCommandLineParser>
#include <QGuiApplication>
#include <QIcon>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QTimer>
#include <QUrl>

using namespace Qt::StringLiterals;

int main(int argc, char **argv)
{
    // Qt WebEngine (messages in HTML, loaded when one is opened) needs this
    // set before the application object exists.
    QCoreApplication::setAttribute(Qt::AA_ShareOpenGLContexts);
    QGuiApplication app(argc, argv);
    KLocalizedString::setApplicationDomain("postling");
    if (qEnvironmentVariableIsEmpty("QT_QUICK_CONTROLS_STYLE")) {
        QQuickStyle::setStyle(u"org.kde.desktop"_s);
    }

    KAboutData about(u"postling"_s, i18nc("@title", "Postling"), QStringLiteral(POSTLING_VERSION), i18n("Mail"), KAboutLicense::GPL_V3,
                     i18n("© 2026 masterxq"));
    about.setDesktopFileName(QString::fromLatin1(Postling::AppId));
    // The name on the bus comes from this domain: io.github.masterxq.postling,
    // as the desktop entry and the service file say.
    about.setOrganizationDomain("masterxq.github.io");
    KAboutData::setApplicationData(about);
    QGuiApplication::setWindowIcon(QIcon::fromTheme(QString::fromLatin1(Postling::AppId)));

    QCommandLineParser parser;
    about.setupCommandLine(&parser);
    // For development: saves a picture of the window after its first seconds and quits.
    QCommandLineOption message(u"message"_s, i18nc("@info:shell", "Open the message with this number."), u"number"_s);
    parser.addOption(message);
    QCommandLineOption screenshot(u"screenshot"_s, u"Save a picture of the window and quit."_s, u"file"_s);
    parser.addOption(screenshot);
    parser.process(app);
    about.processCommandLine(&parser);

    KDBusService service(KDBusService::Unique);
    // Without a platform theme (other desktops) there is no icon theme set.
    if (QIcon::themeName().isEmpty() || QIcon::themeName() == u"hicolor"_s) {
        QIcon::setThemeName(u"breeze"_s);
    }

    QQmlApplicationEngine engine;
    engine.rootContext()->setContextObject(new KLocalizedContext(&engine));
    engine.loadFromModule("io.github.masterxq.postling", "Main");
    if (engine.rootObjects().isEmpty()) {
        return 1;
    }
    auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().constFirst());
    // What the application is asked to show: postling:message/<row>,
    // postling:folder/<row> (from the notifications) or mailto:...
    auto open = [window](const QString &target) {
        if (target.startsWith(u"mailto:"_s, Qt::CaseInsensitive)) {
            QMetaObject::invokeMethod(window, "compose", Q_ARG(QString, u"mailto"_s), Q_ARG(double, 0), Q_ARG(QString, target));
        } else if (target.startsWith(u"postling:message/"_s)) {
            QMetaObject::invokeMethod(window, "showMessage", Q_ARG(double, target.section(u'/', 1).toDouble()));
        } else if (target.startsWith(u"postling:folder/"_s)) {
            QMetaObject::invokeMethod(window, "openFolder", Q_ARG(double, target.section(u'/', 1).toDouble()));
        }
    };
    auto raise = [window] {
        window->show();
        window->raise();
        window->requestActivate();
    };
    QObject::connect(&service, &KDBusService::activateRequested, window, [raise, open](const QStringList &arguments) {
        raise();
        // Started a second time: its arguments arrive here.
        for (int i = 1; i < arguments.size(); ++i) {
            if (arguments.at(i) == u"--message"_s && i + 1 < arguments.size()) {
                open(u"postling:message/"_s + arguments.at(++i));
            } else if (!arguments.at(i).startsWith(u'-')) {
                open(arguments.at(i));
            }
        }
    });
    QObject::connect(&service, &KDBusService::openRequested, window, [raise, open](const QList<QUrl> &urls) {
        raise();
        for (const QUrl &url : urls) {
            open(url.toString());
        }
    });
    if (parser.isSet(message)) {
        open(u"postling:message/"_s + parser.value(message));
    }
    const QStringList positional = parser.positionalArguments();
    for (const QString &argument : positional) {
        open(argument);
    }
    if (parser.isSet(screenshot) && window) {
        // For the pictures: a state to bring the window into first, see Main.qml.
        QMetaObject::invokeMethod(window, "shotState", Q_ARG(QString, qEnvironmentVariable("POSTLING_SHOT")));
        QTimer::singleShot(qMax(1500, qEnvironmentVariableIntValue("POSTLING_SHOT_MS")), window, [window, file = parser.value(screenshot)] {
            window->grabWindow().save(file);
            QCoreApplication::quit();
        });
    }
    return app.exec();
}
