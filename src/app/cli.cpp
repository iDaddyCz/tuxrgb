#include "cli.h"
#include "app.h"
#include "api/lightjson.h"
#include "api/mcpstdio.h"
#include <QCoreApplication>
#include <QDBusConnection>
#include <QDBusConnectionInterface>
#include <QDBusInterface>
#include <QDBusReply>
#include <QJsonArray>
#include <QJsonDocument>
#include <QProcess>
#include <QTextStream>
#include <QTimer>

namespace {
QTextStream out(stdout), err(stderr);

const char *kHelp = R"(TuxRGB: control smart lights (Govee, Hue, WLED, LIFX, WiZ, Yeelight, Shelly,
Home Assistant, OpenRGB, other MCP servers) and make them follow the screen

Usage:
  tuxrgb                              open the window (or raise the running one)
  tuxrgb --background [--sync]        start in the tray; --sync also starts screen sync
  tuxrgb list                         show known lights
  tuxrgb groups                       show light groups
  tuxrgb on|off <light>               switch lights; <light> is an id, name, IP, group, brand, model or "all"
  tuxrgb set <light> [--on|--off] [--brightness 1-100] [--color RRGGBB] [--temp 2000-9000]
  tuxrgb sync start [--profile <name>]
  tuxrgb sync stop|toggle|status
  tuxrgb sync profiles                show screen sync profiles
  tuxrgb sync profile [<name>]        show or switch the screen sync profile
  tuxrgb api                          show where the HTTP API and MCP endpoint listen
  tuxrgb api-key [--new]              print the API key (--new replaces it)
  tuxrgb mcp                          MCP server on stdin/stdout, for agents that run a command
  tuxrgb show | quit                  show the window / stop the running instance
)";

void printGroups(const QString &json) {
    const QJsonArray arr = QJsonDocument::fromJson(json.toUtf8()).array();
    if (arr.isEmpty()) { out << "No groups yet. Make one in the TuxRGB window (Groups, +).\n"; return; }
    out << QStringLiteral("%1 %2 %3 %4\n").arg("NAME", -20).arg("ID", -16).arg("STATE", -8).arg("LIGHTS");
    for (const QJsonValue &v : arr) {
        const QJsonObject g = v.toObject();
        const QString state = !g["online"].toBool() ? "offline" : g["busy"].toBool() ? "busy" : g["on"].toBool() ? "on" : "off";
        out << QStringLiteral("%1 %2 %3 %4\n").arg(g["name"].toString().left(20), -20).arg(g["id"].toString().left(16), -16)
                   .arg(state, -8).arg(g["member_names"].toVariant().toStringList().join(", "));
    }
}

void printProfiles(const QString &json) {
    out << QStringLiteral("  %1 %2 %3\n").arg("NAME", -16).arg("ID", -16).arg("STARTS WITH");
    for (const QJsonValue &v : QJsonDocument::fromJson(json.toUtf8()).array()) {
        const QJsonObject p = v.toObject();
        const QStringList apps = p["apps"].toVariant().toStringList();
        out << QStringLiteral("%1 %2 %3 %4\n").arg(p["active"].toBool() ? "*" : " ").arg(p["name"].toString().left(16), -16)
                   .arg(p["id"].toString().left(16), -16).arg(apps.isEmpty() ? "-" : apps.join(", "));
    }
}

void printDevices(const QString &json) {
    const QJsonArray arr = QJsonDocument::fromJson(json.toUtf8()).array();
    if (arr.isEmpty()) { out << "No lights found.\n"; return; }
    out << QStringLiteral("%1 %2 %3 %4 %5 %6 %7\n").arg("NAME", -26).arg("BRAND", -15).arg("MODEL", -12).arg("ADDRESS", -16)
               .arg("STATE", -8).arg("BRIGHT", -7).arg("COLOUR");
    for (const QJsonValue &v : arr) {
        const QJsonObject d = v.toObject();
        const QString state = !d["online"].toBool() ? "offline" : d["busy"].toBool() ? "busy" : d["on"].toBool() ? "on" : "off";
        const QStringList caps = d["capabilities"].toVariant().toStringList();
        const QString colour = !caps.contains("color") && !caps.contains("color_temp") ? "-"
                             : d["color_temp_kelvin"].toInt() > 0 ? QString::number(d["color_temp_kelvin"].toInt()) + " K" : d["color"].toString();
        const QString bright = caps.contains("brightness") ? QString::number(d["brightness"].toInt()) + "%" : "-";
        out << QStringLiteral("%1 %2 %3 %4 %5 %6 %7\n").arg(d["name"].toString().left(26), -26).arg(d["brand_title"].toString().left(15), -15)
                   .arg(d["model_code"].toString().left(12), -12).arg(d["address"].toString().left(16), -16)
                   .arg(state, -8).arg(bright, -7).arg(colour);
    }
}

struct SetArgs { QString target; int power = -1, brightness = -1, temp = -1; QString color; bool ok = true; };

SetArgs parseSet(const QStringList &a) {
    SetArgs s;
    s.target = a.value(0);
    for (int i = 1; i < a.size(); ++i) {
        if (a[i] == "--on") s.power = 1;
        else if (a[i] == "--off") s.power = 0;
        else if (a[i] == "--brightness" && i + 1 < a.size()) s.brightness = a[++i].toInt();
        else if (a[i] == "--color" && i + 1 < a.size()) s.color = a[++i];
        else if (a[i] == "--temp" && i + 1 < a.size()) s.temp = a[++i].toInt();
        else s.ok = false;
    }
    if (s.target.isEmpty() || s.target.startsWith("--")) s.ok = false;
    return s;
}
}

int runCli(int argc, char **argv) {
    static const QStringList commands{"list", "groups", "on", "off", "set", "sync", "show", "quit", "api", "api-key", "mcp", "help", "--help", "-h", "--version"};
    if (argc < 2 || !commands.contains(QString::fromLocal8Bit(argv[1]))) return -1;

    if (QString::fromLocal8Bit(argv[1]) == "mcp") return runMcpStdio(argc, argv);
    QCoreApplication app(argc, argv);
    QStringList args = app.arguments().mid(1);
    const QString cmd = args.takeFirst();
    if (cmd == "help" || cmd == "--help" || cmd == "-h") { out << kHelp; return 0; }
    if (cmd == "--version") { out << "tuxrgb " << TUXRGB_VERSION << "\n"; return 0; }

    SetArgs set;
    if (cmd == "on" || cmd == "off") { set.target = args.value(0); set.power = cmd == "on"; set.ok = !set.target.isEmpty(); }
    if (cmd == "set") set = parseSet(args);
    const bool isSet = cmd == "on" || cmd == "off" || cmd == "set";
    if (isSet && !set.ok) { err << kHelp; return 2; }
    const QString sub = args.value(0);
    if (cmd == "sync" && !QStringList{"start", "stop", "toggle", "status", "profile", "profiles"}.contains(sub)) { err << kHelp; return 2; }
    // sync start --profile <name>, sync profile <name>
    const int profileAt = args.indexOf("--profile");
    const QString profile = sub == "profile" ? args.value(1) : profileAt > 0 ? args.value(profileAt + 1) : QString();
    if (profileAt > 0 && profile.isEmpty()) { err << kHelp; return 2; }

    // Only talk to an instance that is already there, except for the commands that need one:
    // those ask the session bus to start TuxRGB (D-Bus activation), so it runs as its own unit.
    auto bus = QDBusConnection::sessionBus();
    bool up = bus.interface() && bus.interface()->isServiceRegistered(kDBusService).value();
    const bool needsInstance = cmd == "show" || cmd == "api" || cmd == "api-key"
                            || (cmd == "sync" && QStringList{"start", "toggle", "profile", "profiles"}.contains(sub));
    if (!up && needsInstance && bus.interface())
        up = bus.interface()->startService(kDBusService).isValid();
    if (up) {
        QDBusInterface running(kDBusService, kDBusPath, kDBusService, bus);
        if (cmd == "list") { printDevices(QDBusReply<QString>(running.call("ListDevices")).value()); return 0; }
        if (cmd == "groups") { printGroups(QDBusReply<QString>(running.call("ListGroups")).value()); return 0; }
        if (cmd == "show") { running.call("ShowWindow"); return 0; }
        if (cmd == "api-key") {
            out << QDBusReply<QString>(running.call(sub == "--new" ? "NewApiKey" : "ApiKey")).value() << "\n";
            return 0;
        }
        if (cmd == "api") {
            const QJsonObject a = QJsonDocument::fromJson(QDBusReply<QString>(running.call("ApiInfo")).value().toUtf8()).object();
            out << "API: " << a["status"].toString() << "\n";
            if (a["listening"].toBool()) {
                out << "  REST    " << a["local"].toString() << "/api/v1\n";
                if (!a["lan"].toString().isEmpty()) out << "  LAN     " << a["lan"].toString() << "/api/v1\n";
                out << "  Events  " << a["local"].toString() << "/api/v1/events\n";
                out << "  MCP     " << a["local"].toString() << "/mcp   (or run: tuxrgb mcp)\n";
                out << "  Key     tuxrgb api-key\n";
            }
            return 0;
        }
        if (cmd == "quit") { running.call("Quit"); return 0; }
        if (cmd == "sync") {
            if (sub == "profiles") { printProfiles(QDBusReply<QString>(running.call("ListProfiles")).value()); return 0; }
            bool found = true;
            if (sub == "start") found = QDBusReply<bool>(running.call("SyncStartProfile", profile)).value();
            else if (sub == "stop") running.call("SyncStop");
            else if (sub == "toggle") running.call("SyncToggle");
            else if (sub == "profile" && !profile.isEmpty()) found = QDBusReply<bool>(running.call("SetSyncProfile", profile)).value();
            if (!found) { err << "No profile \"" << profile << "\". Run: tuxrgb sync profiles\n"; return 1; }
            out << "Screen sync: " << QDBusReply<QString>(running.call("SyncState")).value()
                << "  (profile " << QDBusReply<QString>(running.call("SyncProfile")).value() << ")\n";
            return 0;
        }
        bool found = true;
        auto call = [&](const char *method, const QVariant &arg) {
            found &= QDBusReply<bool>(running.call(method, set.target, arg)).value();
        };
        if (set.brightness >= 0) call("SetBrightness", set.brightness);
        if (!set.color.isEmpty()) call("SetColor", set.color);
        if (set.temp >= 0) call("SetColorTemp", set.temp);
        if (set.power >= 0) call("SetPower", set.power == 1);
        if (!found) { err << "No light or group matches \"" << set.target << "\" (or the colour is invalid).\n"; return 1; }
        return 0;
    }

    // no running instance
    if (cmd == "show") { QProcess::startDetached(QCoreApplication::applicationFilePath(), {}); return 0; }
    if (cmd == "quit") return 0;
    if (cmd == "api" || cmd == "api-key") { err << "TuxRGB could not be started.\n"; return 1; }
    if (cmd == "sync") {
        if (sub == "start" || sub == "toggle") {
            QStringList startArgs{"--background", "--sync"};
            if (!profile.isEmpty()) startArgs << "--profile" << profile;
            QProcess::startDetached(QCoreApplication::applicationFilePath(), startArgs);
            out << "Screen sync: starting\n";
        } else if (sub == "profile" || sub == "profiles") {
            err << "TuxRGB could not be started.\n";
            return 1;
        } else {
            out << "Screen sync: off\n";
        }
        return 0;
    }

    Config config;
    DeviceManager mgr(&config);
    registerDrivers(&mgr);
    mgr.start();
    int rc = 0;
    QTimer::singleShot(2500, &app, [&] {
        if (cmd == "list") { printDevices(devicesJson(&mgr)); app.quit(); return; }
        if (cmd == "groups") {
            QJsonArray arr;
            for (LightGroup *g : mgr.groups()->groups()) arr << lightjson::group(g);
            printGroups(QString::fromUtf8(QJsonDocument(arr).toJson()));
            app.quit();
            return;
        }
        const QColor c(set.color.startsWith('#') ? set.color : '#' + set.color);
        if (!set.color.isEmpty() && !c.isValid()) { err << "Invalid colour.\n"; rc = 1; app.quit(); return; }
        const bool found = applyToDevices(&mgr, set.target, [&](Device *d) {
            if (set.brightness >= 0) d->setBrightness(set.brightness);
            if (!set.color.isEmpty()) d->setColor(c);
            if (set.temp >= 0) d->setColorTemp(set.temp);
            if (set.power >= 0) d->setOn(set.power == 1);
        });
        if (!found) { err << "No light or group matches \"" << set.target << "\".\n"; rc = 1; app.quit(); return; }
        QTimer::singleShot(1800, &app, [&] { config.saveNow(); app.quit(); });
    });
    app.exec();
    config.saveNow();
    return rc;
}
