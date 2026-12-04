#include "app/app.h"
#include "app/cli.h"
#include "app/screenpreview.h"
#include <QApplication>
#include <QDBusConnection>
#include <QDBusInterface>
#include <QIcon>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickWindow>
#include <QSocketNotifier>
#include <QTimer>
#include <csignal>
#include <sys/socket.h>
#include <unistd.h>

static int sigFd[2];
static void onUnixSignal(int) {
    char c = 1;
    (void)!::write(sigFd[0], &c, 1);
}

int main(int argc, char **argv) {
    if (const int rc = runCli(argc, argv); rc >= 0) return rc;

    QApplication qapp(argc, argv);
    QApplication::setApplicationName("tuxrgb");
    QApplication::setApplicationDisplayName("TuxRGB");
    QApplication::setApplicationVersion(TUXRGB_VERSION);
    QGuiApplication::setDesktopFileName("cz.idaddy.TuxRGB");
    QApplication::setWindowIcon(QIcon(":/data/cz.idaddy.TuxRGB.svg"));
    QApplication::setQuitOnLastWindowClosed(false);

    const QStringList args = qapp.arguments();
    const bool background = args.contains("--background");
    const int grabAt = args.indexOf("--grab");          // development aid: save a picture of the window and quit
    const QString grabFile = grabAt > 0 ? args.value(grabAt + 1) : QString();
    const int pageAt = args.indexOf("--page");
    const QString page = pageAt > 0 ? args.value(pageAt + 1) : QString();
    // development aid: a second copy without D-Bus or tray (use its own XDG_CONFIG_HOME and API port)
    const bool standalone = !grabFile.isEmpty() || args.contains("--standalone");
    const int profileAt = args.indexOf("--profile");    // screen sync profile to use (with --sync: to start with)
    const QString profile = profileAt > 0 ? args.value(profileAt + 1) : QString();

    auto bus = QDBusConnection::sessionBus();
    if (!standalone && !bus.registerService(kDBusService)) {
        QDBusInterface running(kDBusService, kDBusPath, kDBusService, bus);
        if (args.contains("--sync")) running.call("SyncStartProfile", profile);
        else if (!profile.isEmpty()) running.call("SetSyncProfile", profile);
        if (!background) running.call("ShowWindow");
        return 0;
    }

    App tuxrgb;
    if (!standalone)
        bus.registerObject(kDBusPath, new DBusApi(&tuxrgb), QDBusConnection::ExportAllSlots);

    qmlRegisterType<ScreenPreview>("TuxRGB", 1, 0, "ScreenPreview");
    QQmlApplicationEngine engine;
    engine.rootContext()->setContextProperty("app", &tuxrgb);
    engine.load(QUrl("qrc:/qml/Main.qml"));
    if (engine.rootObjects().isEmpty()) return 1;
    auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().constFirst());
    tuxrgb.attachWindow(window);
    if (!standalone) tuxrgb.setupTray();
    if (!page.isEmpty()) window->setProperty("startPage", page);
    if (!background) window->show();
    if (!profile.isEmpty()) tuxrgb.sync()->profiles()->activate(profile);
    if (args.contains("--sync")) QTimer::singleShot(1500, tuxrgb.sync(), &SyncEngine::start);

    if (!grabFile.isEmpty())
        QTimer::singleShot(3500, &qapp, [&] {
            window->grabWindow().save(grabFile);
            qapp.quit();
        });

    // SIGINT / SIGTERM: leave through the event loop so the lights are put back
    if (::socketpair(AF_UNIX, SOCK_STREAM, 0, sigFd) == 0) {
        auto *notifier = new QSocketNotifier(sigFd[1], QSocketNotifier::Read, &qapp);
        QObject::connect(notifier, &QSocketNotifier::activated, &qapp, [] {
            char c;
            (void)!::read(sigFd[1], &c, 1);
            QCoreApplication::quit();
        });
        std::signal(SIGINT, onUnixSignal);
        std::signal(SIGTERM, onUnixSignal);
    }
    QObject::connect(&qapp, &QCoreApplication::aboutToQuit, &tuxrgb, [&tuxrgb] { tuxrgb.shutdown(); });
    return qapp.exec();
}
