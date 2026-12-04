#pragma once
#include "core/config.h"
#include "core/devicemanager.h"
#include "sync/syncengine.h"
#include "api/apiserver.h"
#include <QObject>

class QQuickWindow;
class QSystemTrayIcon;

inline const QString kDBusService = QStringLiteral("cz.idaddy.TuxRGB");
inline const QString kDBusPath = QStringLiteral("/TuxRGB");

void registerDrivers(DeviceManager *mgr);   // every brand TuxRGB knows
QString devicesJson(DeviceManager *mgr);
bool applyToDevices(DeviceManager *mgr, const QString &target, const std::function<void(Device *)> &fn);

// Application facade used by QML, the tray and the D-Bus service.
class App : public QObject {
    Q_OBJECT
    Q_PROPERTY(DeviceManager *devices READ devices CONSTANT)
    Q_PROPERTY(SyncEngine *sync READ sync CONSTANT)
    Q_PROPERTY(ApiServer *api READ api CONSTANT)
    Q_PROPERTY(bool startAtLogin READ startAtLogin WRITE setStartAtLogin NOTIFY settingsChanged)
    Q_PROPERTY(bool syncOnLaunch READ syncOnLaunch WRITE setSyncOnLaunch NOTIFY settingsChanged)
    Q_PROPERTY(QString firewallName READ firewallName CONSTANT)
    Q_PROPERTY(QString firewallCommand READ firewallCommand NOTIFY firewallChanged)
    Q_PROPERTY(QString version READ version CONSTANT)
public:
    explicit App(QObject *parent = nullptr);

    DeviceManager *devices() { return &m_devices; }
    SyncEngine *sync() { return &m_sync; }
    ApiServer *api() { return &m_api; }
    bool startAtLogin() const;
    void setStartAtLogin(bool v);
    bool syncOnLaunch() const { return m_config.value("syncOnLaunch").toBool(); }
    void setSyncOnLaunch(bool v);
    QString firewallName() const { return m_firewall; }
    QString firewallCommand() const;
    QString version() const { return QStringLiteral(TUXRGB_VERSION); }

    void attachWindow(QQuickWindow *w);
    QQuickWindow *window() const { return m_window; }
    void setupTray();
    void shutdown();

    Q_INVOKABLE void copyText(const QString &text);
    Q_INVOKABLE void windowClosed();
    Q_INVOKABLE void allOff();

public slots:
    void showWindow();

signals:
    void settingsChanged();
    void firewallChanged();

private slots:
    void onAutostartResponse(uint response, const QVariantMap &results);

private:
    void detectFirewall();
    void requestAutostart(bool v);   // Flatpak: Background portal
    QString m_autostartRequest;
    Config m_config;
    DeviceManager m_devices{&m_config};
    SyncEngine m_sync{&m_config, &m_devices};
    ApiServer m_api{&m_config, &m_devices, &m_sync};
    QQuickWindow *m_window = nullptr;
    QSystemTrayIcon *m_tray = nullptr;
    QString m_firewall, m_subnet;
    bool m_down = false;
};

// Exported on the session bus as cz.idaddy.TuxRGB at /TuxRGB.
class DBusApi : public QObject {
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "cz.idaddy.TuxRGB")
public:
    explicit DBusApi(App *app) : QObject(app), m_app(app) {}
public slots:
    QString ListDevices();
    bool SetPower(const QString &target, bool on);
    bool SetBrightness(const QString &target, int percent);
    bool SetColor(const QString &target, const QString &hex);
    bool SetColorTemp(const QString &target, int kelvin);
    bool SyncStart();
    bool SyncStartProfile(const QString &profile);   // false if there is no such profile
    bool SetSyncProfile(const QString &profile);
    QString SyncProfile();                            // the active profile's name
    QString ListProfiles();
    QString ListGroups();
    bool SyncStop();
    bool SyncToggle();
    bool SyncActive();
    QString SyncState();
    QString ApiKey();
    QString NewApiKey();
    QString ApiInfo();
    void ShowWindow();
    bool SaveWindowPicture(const QString &path);   // support aid: writes a PNG of the window
    void Quit();
private:
    App *m_app;
};
