#include "app.h"
#include "api/lightjson.h"
#include "drivers/govee.h"
#include "drivers/goveecloud.h"
#include "drivers/homeassistant.h"
#include "drivers/hue.h"
#include "drivers/lifx.h"
#include "drivers/lifxcloud.h"
#include "drivers/mcpclient.h"
#include "drivers/openrgb.h"
#include "drivers/shelly.h"
#include "drivers/wiz.h"
#include "drivers/wled.h"
#include "drivers/yeelight.h"
#include <QActionGroup>
#include <QApplication>
#include <QClipboard>
#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusPendingCall>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QMenu>
#include <QNetworkInterface>
#include <QProcess>
#include <QQuickWindow>
#include <QStandardPaths>
#include <QSystemTrayIcon>

void registerDrivers(DeviceManager *mgr) {
    mgr->addDriver(new GoveeDriver(mgr));
    mgr->addDriver(new HueDriver(mgr));
    mgr->addDriver(new WledDriver(mgr));
    mgr->addDriver(new LifxDriver(mgr));
    mgr->addDriver(new WizDriver(mgr));
    mgr->addDriver(new YeelightDriver(mgr));
    mgr->addDriver(new ShellyDriver(mgr));
    mgr->addDriver(new HomeAssistantDriver(mgr));
    mgr->addDriver(new OpenRgbDriver(mgr));
    mgr->addDriver(new McpDriver(mgr));
    mgr->addDriver(new GoveeCloudDriver(mgr));
    mgr->addDriver(new LifxCloudDriver(mgr));
}

QString devicesJson(DeviceManager *mgr) {
    QJsonArray arr;
    for (Device *d : mgr->devices()) arr << lightjson::light(d);
    return QString::fromUtf8(QJsonDocument(arr).toJson(QJsonDocument::Compact));
}

bool applyToDevices(DeviceManager *mgr, const QString &target, const std::function<void(Device *)> &fn) {
    const auto list = mgr->match(target);
    for (Device *d : list) fn(d);
    return !list.isEmpty();
}

static QString autostartPath() {
    return QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation) + "/autostart/cz.idaddy.TuxRGB.desktop";
}

App::App(QObject *parent) : QObject(parent) {
    registerDrivers(&m_devices);
    m_devices.start();
    m_api.start();
    connect(&m_api, &ApiServer::changed, this, &App::firewallChanged);
    detectFirewall();
    if (syncOnLaunch()) QTimer::singleShot(2500, &m_sync, &SyncEngine::start);
}

// Inside a Flatpak, ~/.config/autostart is the sandbox's own and the session never reads it;
// the Background portal writes the host's autostart entry instead.
static bool inFlatpak() { return QFile::exists(QStringLiteral("/.flatpak-info")); }

bool App::startAtLogin() const {
    if (inFlatpak()) return m_config.value("startAtLogin").toBool();
    return QFile::exists(autostartPath());
}

void App::requestAutostart(bool v) {
    auto bus = QDBusConnection::sessionBus();
    const QString portal = QStringLiteral("org.freedesktop.portal.Desktop");
    const QString token = QStringLiteral("tuxrgb_bg%1").arg(QCoreApplication::applicationPid());
    QString sender = bus.baseService().mid(1);
    sender.replace('.', '_');
    m_autostartRequest = QStringLiteral("/org/freedesktop/portal/desktop/request/%1/%2").arg(sender, token);
    bus.connect(portal, m_autostartRequest, "org.freedesktop.portal.Request", "Response", this,
                SLOT(onAutostartResponse(uint,QVariantMap)));
    QDBusMessage msg = QDBusMessage::createMethodCall(portal, QStringLiteral("/org/freedesktop/portal/desktop"),
                                                      QStringLiteral("org.freedesktop.portal.Background"),
                                                      QStringLiteral("RequestBackground"));
    msg << QString() << QVariantMap{{"handle_token", token},
                                    {"reason", tr("Start TuxRGB in the tray when you log in")},
                                    {"autostart", v},
                                    {"commandline", QStringList{"tuxrgb", "--background"}}};
    bus.asyncCall(msg);
}

void App::onAutostartResponse(uint response, const QVariantMap &results) {
    QDBusConnection::sessionBus().disconnect(QStringLiteral("org.freedesktop.portal.Desktop"), m_autostartRequest,
                                             "org.freedesktop.portal.Request", "Response", this,
                                             SLOT(onAutostartResponse(uint,QVariantMap)));
    m_config.setValue("startAtLogin", response == 0 && results.value("autostart").toBool());
    emit settingsChanged();
}

void App::setStartAtLogin(bool v) {
    if (v == startAtLogin()) return;
    if (inFlatpak()) {
        requestAutostart(v);
        return;   // settingsChanged follows the portal's answer
    }
    if (v) {
        QDir().mkpath(QFileInfo(autostartPath()).absolutePath());
        QFile f(autostartPath());
        if (f.open(QIODevice::WriteOnly)) {
            const QString exe = qEnvironmentVariableIsSet("APPIMAGE") ? qEnvironmentVariable("APPIMAGE")
                                                                      : QCoreApplication::applicationFilePath();
            f.write(QStringLiteral("[Desktop Entry]\nType=Application\nName=TuxRGB\nComment=Smart light control\n"
                                   "Exec=\"%1\" --background\nIcon=cz.idaddy.TuxRGB\nX-GNOME-Autostart-enabled=true\n").arg(exe).toUtf8());
        }
    } else {
        QFile::remove(autostartPath());
    }
    emit settingsChanged();
}

void App::setSyncOnLaunch(bool v) {
    m_config.setValue("syncOnLaunch", v);
    emit settingsChanged();
}

void App::detectFirewall() {
    auto active = [](const QString &unit) {
        QProcess p;
        p.start("systemctl", {"is-active", "--quiet", unit});
        return p.waitForFinished(1500) && p.exitStatus() == QProcess::NormalExit && p.exitCode() == 0;
    };
    QString subnet;
    for (const QNetworkInterface &iface : QNetworkInterface::allInterfaces()) {
        if (!(iface.flags() & QNetworkInterface::IsUp) || (iface.flags() & QNetworkInterface::IsLoopBack)) continue;
        if (iface.type() == QNetworkInterface::Virtual || iface.name().startsWith("docker") || iface.name().startsWith("br-")
            || iface.name().startsWith("veth") || iface.name().startsWith("virbr")) continue;
        for (const QNetworkAddressEntry &e : iface.addressEntries()) {
            if (e.ip().protocol() != QAbstractSocket::IPv4Protocol || e.ip().isLinkLocal() || !subnet.isEmpty()) continue;
            const quint32 net = e.ip().toIPv4Address() & e.netmask().toIPv4Address();
            subnet = QStringLiteral("%1/%2").arg(QHostAddress(net).toString()).arg(e.prefixLength());
        }
    }
    m_subnet = subnet;
    if (active("ufw")) m_firewall = "ufw";
    else if (active("firewalld")) m_firewall = "firewalld";
}

// Light replies come back to fixed local UDP ports (Govee 4002, LIFX 56700, WiZ 38900,
// Yeelight 1983); the API's TCP port is only needed when other devices should reach it.
QString App::firewallCommand() const {
    const QString udp = "4002,56700,38900,1983";
    const bool lan = m_api.enabled() && m_api.lanAccess();
    const QString from = m_subnet.isEmpty() ? QString() : QStringLiteral("from %1 ").arg(m_subnet);
    if (m_firewall == "ufw") {
        QString cmd = QStringLiteral("sudo ufw allow proto udp %1to any port %2 comment 'TuxRGB light replies'").arg(from, udp);
        if (lan) cmd += QStringLiteral(" && sudo ufw allow proto tcp %1to any port %2 comment 'TuxRGB API'").arg(from).arg(m_api.port());
        return cmd;
    }
    if (m_firewall == "firewalld") {
        QString cmd = "sudo firewall-cmd --permanent --add-port=4002/udp --add-port=56700/udp --add-port=38900/udp --add-port=1983/udp";
        if (lan) cmd += QStringLiteral(" --add-port=%1/tcp").arg(m_api.port());
        return cmd + " && sudo firewall-cmd --reload";
    }
    return {};
}

void App::attachWindow(QQuickWindow *w) { m_window = w; }

void App::showWindow() {
    if (!m_window) return;
    m_window->show();
    m_window->raise();
    m_window->requestActivate();
}

void App::windowClosed() {
    // without a tray there is no way back to a hidden window, so closing ends the app
    if (!m_tray && !m_sync.active()) QCoreApplication::quit();
}

void App::allOff() {
    for (Device *d : m_devices.devices())
        if (!d->busy()) d->setOn(false);
}

void App::copyText(const QString &text) { QGuiApplication::clipboard()->setText(text); }

void App::setupTray() {
    if (!QSystemTrayIcon::isSystemTrayAvailable()) return;
    m_tray = new QSystemTrayIcon(QIcon(":/data/cz.idaddy.TuxRGB.svg"), this);
    m_tray->setToolTip("TuxRGB");
    auto *menu = new QMenu;
    menu->addAction(tr("Open TuxRGB"), this, &App::showWindow);
    QAction *sync = menu->addAction(tr("Screen sync"));
    sync->setCheckable(true);
    connect(sync, &QAction::triggered, &m_sync, &SyncEngine::toggle);
    connect(&m_sync, &SyncEngine::stateChanged, sync, [this, sync] { sync->setChecked(m_sync.active()); });
    // profiles and groups change rarely, so their menus are filled each time the menu opens
    QMenu *profiles = menu->addMenu(tr("Screen sync profile"));
    QMenu *groups = menu->addMenu(tr("Groups"));
    connect(menu, &QMenu::aboutToShow, this, [this, profiles, groups] {
        profiles->clear();
        auto *choice = new QActionGroup(profiles);
        for (const QJsonValue &v : m_sync.profiles()->profiles()) {
            const QString id = v.toObject().value("id").toString();
            QAction *a = profiles->addAction(v.toObject().value("name").toString(), this, [this, id] { m_sync.profiles()->activate(id); });
            a->setCheckable(true);
            a->setChecked(id == m_sync.profiles()->active());
            choice->addAction(a);
        }
        groups->clear();
        groups->menuAction()->setVisible(m_devices.groups()->count() > 0);
        for (LightGroup *g : m_devices.groups()->groups()) {
            QAction *a = groups->addAction(g->name());
            a->setCheckable(true);
            a->setChecked(g->on());
            a->setEnabled(g->online() && !g->busy());
            const QString id = g->id();
            connect(a, &QAction::toggled, this, [this, id](bool on) {
                if (LightGroup *grp = m_devices.groups()->byId(id)) grp->setOn(on);
            });
        }
    });
    menu->addAction(tr("All lights off"), this, &App::allOff);
    menu->addSeparator();
    menu->addAction(tr("Quit"), qApp, &QCoreApplication::quit);
    m_tray->setContextMenu(menu);
    connect(m_tray, &QSystemTrayIcon::activated, this, [this](QSystemTrayIcon::ActivationReason r) {
        if (r != QSystemTrayIcon::Trigger) return;
        if (m_window && m_window->isVisible()) m_window->hide();
        else showWindow();
    });
    m_tray->show();
}

void App::shutdown() {
    if (m_down) return;
    m_down = true;
    m_sync.shutdown();
    m_config.saveNow();
}

QString DBusApi::ListDevices() { return devicesJson(m_app->devices()); }
bool DBusApi::SetPower(const QString &t, bool on) {
    return applyToDevices(m_app->devices(), t, [on](Device *d) { d->setOn(on); });
}
bool DBusApi::SetBrightness(const QString &t, int percent) {
    return applyToDevices(m_app->devices(), t, [percent](Device *d) { d->setBrightness(percent); });
}
bool DBusApi::SetColor(const QString &t, const QString &hex) {
    const QColor c(hex.startsWith('#') ? hex : '#' + hex);
    if (!c.isValid()) return false;
    return applyToDevices(m_app->devices(), t, [c](Device *d) { d->setColor(c); });
}
bool DBusApi::SetColorTemp(const QString &t, int kelvin) {
    return applyToDevices(m_app->devices(), t, [kelvin](Device *d) { d->setColorTemp(kelvin); });
}
bool DBusApi::SyncStart() { m_app->sync()->start(); return m_app->sync()->active(); }
bool DBusApi::SyncStartProfile(const QString &profile) { return m_app->sync()->profiles()->start(profile); }
bool DBusApi::SetSyncProfile(const QString &profile) { return m_app->sync()->profiles()->activate(profile); }
QString DBusApi::SyncProfile() { return m_app->sync()->profiles()->activeName(); }
QString DBusApi::ListProfiles() {
    SyncProfiles *p = m_app->sync()->profiles();
    QJsonArray arr;
    for (const QJsonValue &v : p->profiles()) arr << p->toJson(v.toObject().value("id").toString());
    return QString::fromUtf8(QJsonDocument(arr).toJson(QJsonDocument::Compact));
}
QString DBusApi::ListGroups() {
    QJsonArray arr;
    for (LightGroup *g : m_app->devices()->groups()->groups()) arr << lightjson::group(g);
    return QString::fromUtf8(QJsonDocument(arr).toJson(QJsonDocument::Compact));
}
bool DBusApi::SyncStop() { m_app->sync()->stop(); return m_app->sync()->active(); }
bool DBusApi::SyncToggle() { m_app->sync()->toggle(); return m_app->sync()->active(); }
bool DBusApi::SyncActive() { return m_app->sync()->active(); }
QString DBusApi::SyncState() {
    const QString e = m_app->sync()->error();
    return e.isEmpty() ? m_app->sync()->state() : m_app->sync()->state() + ": " + e;
}
QString DBusApi::ApiKey() { return m_app->api()->key(); }
QString DBusApi::NewApiKey() { return m_app->api()->newKey(); }
QString DBusApi::ApiInfo() {
    ApiServer *a = m_app->api();
    return QString::fromUtf8(QJsonDocument(QJsonObject{{"enabled", a->enabled()}, {"listening", a->listening()},
        {"status", a->status()}, {"local", a->localUrl()}, {"lan", a->lanUrl()}, {"port", a->port()}}).toJson(QJsonDocument::Compact));
}
void DBusApi::ShowWindow() { m_app->showWindow(); }
bool DBusApi::SaveWindowPicture(const QString &path) {
    QQuickWindow *w = m_app->window();
    return w && w->isVisible() && w->grabWindow().save(path);
}
void DBusApi::Quit() { QCoreApplication::quit(); }
