#include "syncprofiles.h"
#include "syncengine.h"
#include "core/config.h"
#include "core/device.h"
#include "core/devicemanager.h"
#include <QFile>
#include <QProcess>
#include <QRegularExpression>
#include <QStandardPaths>
#include <cstdio>
#include <dirent.h>
#include <fcntl.h>
#include <unistd.h>

namespace {
const QStringList kSettings{"brightness", "saturation", "smoothing", "depth", "gamma", "fps"};

QJsonObject clampSettings(const QJsonObject &s) {
    QJsonObject o;
    if (s.contains("brightness")) o["brightness"] = qBound(1, s.value("brightness").toInt(), 100);
    if (s.contains("saturation")) o["saturation"] = qBound(0.5, s.value("saturation").toDouble(), 2.5);
    if (s.contains("smoothing")) o["smoothing"] = qBound(0.0, s.value("smoothing").toDouble(), 0.95);
    if (s.contains("depth")) o["depth"] = qBound(0.02, s.value("depth").toDouble(), 0.5);
    if (s.contains("gamma")) o["gamma"] = qBound(0.5, s.value("gamma").toDouble(), 2.5);
    if (s.contains("fps")) o["fps"] = qBound(5, s.value("fps").toInt(), 60);
    return o;
}

QJsonObject makeProfile(const QString &id, const QString &name, const QJsonObject &settings) {
    return {{"id", id}, {"name", name}, {"settings", settings}, {"lights", QJsonArray{}}, {"apps", QJsonArray{}}};
}

// Names of the running programs: the kernel's short name (15 characters at most) and the
// file name of argv[0], which for Wine and Proton games is the Windows .exe path.
struct Processes { QSet<QString> names, comms; };

Processes runningProcesses() {
    Processes p;
    DIR *dir = ::opendir("/proc");
    if (!dir) return p;
    char path[300], buf[2048];   // d_name is at most 255 bytes
    auto readProc = [&](const char *pid, const char *file, size_t max) -> ssize_t {
        std::snprintf(path, sizeof path, "/proc/%s/%s", pid, file);
        const int fd = ::open(path, O_RDONLY | O_CLOEXEC);
        if (fd < 0) return -1;
        const ssize_t n = ::read(fd, buf, max);
        ::close(fd);
        return n;
    };
    while (dirent *e = ::readdir(dir)) {
        if (e->d_name[0] < '1' || e->d_name[0] > '9') continue;
        if (ssize_t n = readProc(e->d_name, "comm", 64); n > 0) p.comms.insert(QString::fromLocal8Bit(buf, n).trimmed().toLower());
        const ssize_t n = readProc(e->d_name, "cmdline", sizeof buf - 1);
        if (n <= 0) continue;
        buf[n] = 0;
        QString argv0 = QString::fromLocal8Bit(buf).toLower();   // stops at the first NUL
        if (const int exe = argv0.indexOf(".exe"); exe > 0) argv0.truncate(exe + 4);   // Windows paths have spaces
        else if (const int opt = argv0.indexOf(" -"); opt > 0) argv0.truncate(opt);   // programs that rewrite argv
        argv0 = argv0.section('/', -1).section('\\', -1).trimmed();
        if (argv0.isEmpty()) continue;
        p.names.insert(argv0);
        if (argv0.endsWith(".exe")) p.names.insert(argv0.chopped(4));
    }
    ::closedir(dir);
    return p;
}

bool isRunning(const Processes &p, const QString &name) {
    return p.names.contains(name) || p.comms.contains(name.left(15));
}

// What to look for when a rule names an app: the name itself and, for a desktop file
// ("org.kde.kdenlive" or "mpv.desktop"), the program its Exec line starts.
QStringList processNamesFor(const QString &entry) {
    QString id = entry.trimmed();
    if (id.endsWith(".desktop", Qt::CaseInsensitive)) id.chop(8);
    QStringList out{id.section('/', -1).toLower()};
    const QString file = entry.contains('/') ? entry.trimmed()
                                             : QStandardPaths::locate(QStandardPaths::ApplicationsLocation, id + ".desktop");
    QFile f(file);
    if (file.isEmpty() || !f.open(QIODevice::ReadOnly)) return out;
    QString exec;
    for (const QByteArray &line : f.readAll().split('\n'))
        if (line.startsWith("Exec=")) { exec = QString::fromUtf8(line.mid(5)); break; }
    QStringList args = QProcess::splitCommand(exec);
    while (!args.isEmpty() && (args.first() == "env" || args.first().contains('='))) args.removeFirst();
    if (args.isEmpty()) return out;
    const QString program = args.first().section('/', -1).toLower();
    if (program == "flatpak") {   // the sandboxed program is the --command, or the app id's last part
        QString command;
        for (const QString &a : args)
            if (a.startsWith("--command=")) command = a.mid(10);
        if (command.isEmpty())
            for (const QString &a : args)
                if (a.count('.') >= 2 && !a.startsWith('-')) command = a.section('.', -1);
        if (!command.isEmpty()) out << command.section('/', -1).toLower();
    } else if (program != "steam" && program != "env" && !program.isEmpty()) {
        out << program;   // a Steam shortcut only runs the Steam client, which says nothing about the game
    }
    out.removeDuplicates();
    return out;
}
}

SyncProfiles::SyncProfiles(Config *config, DeviceManager *devices, SyncEngine *engine)
    : QObject(engine), m_config(config), m_devices(devices), m_engine(engine) {
    const QJsonObject saved = config->section("syncProfiles");
    m_list = saved.value("list").toArray();
    if (m_list.isEmpty()) {
        // the settings used before there were profiles become Desktop
        m_list << makeProfile("desktop", tr("Desktop"), clampSettings({{"brightness", engine->brightness()},
                     {"saturation", engine->saturation()}, {"smoothing", engine->smoothing()}, {"depth", engine->depth()},
                     {"gamma", engine->gamma()}, {"fps", engine->fps()}}))
               // quick and vivid
               << makeProfile("game", tr("Game"), {{"brightness", 100}, {"saturation", 1.6}, {"smoothing", 0.25},
                     {"depth", 0.1}, {"gamma", 1.2}, {"fps", 30}})
               // calm, dimmer, and deeper so letterbox bars weigh less
               << makeProfile("film", tr("Film"), {{"brightness", 75}, {"saturation", 1.25}, {"smoothing", 0.8},
                     {"depth", 0.2}, {"gamma", 1.4}, {"fps", 30}});
    }
    m_active = saved.value("active").toString();
    if (indexOf(m_active) < 0) m_active = m_list.first().toObject().value("id").toString();
    save();
    apply();

    connect(engine, &SyncEngine::settingsChanged, this, &SyncProfiles::takeFromEngine);
    connect(engine, &SyncEngine::stateChanged, this, [this] {
        if (m_ruleStarted && !m_engine->active()) m_ruleStarted = false;   // stopped by hand: leave it stopped
    });
    m_rules.setInterval(3000);
    connect(&m_rules, &QTimer::timeout, this, &SyncProfiles::checkRules);
    rebuildRuleNames();
}

int SyncProfiles::indexOf(const QString &id) const {
    for (int i = 0; i < m_list.size(); ++i)
        if (m_list[i].toObject().value("id").toString() == id) return i;
    return -1;
}

QJsonObject SyncProfiles::profile(const QString &id) const { return m_list.at(indexOf(id)).toObject(); }

QString SyncProfiles::find(const QString &needle) const {
    const QString n = needle.trimmed();
    for (const QJsonValue &v : m_list) {
        const QJsonObject p = v.toObject();
        if (p.value("id").toString().compare(n, Qt::CaseInsensitive) == 0 || p.value("name").toString().compare(n, Qt::CaseInsensitive) == 0)
            return p.value("id").toString();
    }
    return {};
}

QJsonObject SyncProfiles::toJson(const QString &id) const {
    QJsonObject p = profile(id);
    p["active"] = id == m_active;
    return p;
}

QVariantList SyncProfiles::listVariant() const {
    QVariantList out;
    for (const QJsonValue &v : m_list) {
        QVariantMap m = v.toObject().toVariantMap();
        m["active"] = m.value("id").toString() == m_active;
        out << m;
    }
    return out;
}

void SyncProfiles::save() {
    m_config->setSection("syncProfiles", {{"active", m_active}, {"list", m_list}});
}

void SyncProfiles::apply() {
    const QJsonObject p = profile(m_active);
    m_engine->applySettings(p.value("settings").toObject());
    m_engine->setLightFilter(p.value("lights").toVariant().toStringList());
}

// Slider moves (from the window, the API or MCP) change the active profile.
void SyncProfiles::takeFromEngine() {
    const int i = indexOf(m_active);
    if (i < 0) return;
    QJsonObject p = m_list[i].toObject();
    const QJsonObject now{{"brightness", m_engine->brightness()}, {"saturation", m_engine->saturation()},
                          {"smoothing", m_engine->smoothing()}, {"depth", m_engine->depth()},
                          {"gamma", m_engine->gamma()}, {"fps", m_engine->fps()}};
    if (p.value("settings").toObject() == now) return;
    p["settings"] = now;
    m_list[i] = p;
    save();
    emit listChanged();
}

bool SyncProfiles::switchTo(const QString &id, bool byRule) {
    if (indexOf(id) < 0) return false;
    if (!byRule && !m_ruleProfile.isEmpty()) {
        // chosen by hand while an app's profile is in use: the person's choice stays after the app quits
        m_ruleProfile.clear();
        m_ruleReturnTo.clear();
        m_ruleNote.clear();
        emit ruleChanged();
    }
    if (id == m_active) return true;
    m_active = id;
    save();
    apply();
    emit activeChanged();
    emit listChanged();
    return true;
}

bool SyncProfiles::activate(const QString &needle) { return switchTo(find(needle), false); }

bool SyncProfiles::start(const QString &needle) {
    if (!needle.isEmpty() && !activate(needle)) return false;
    m_engine->start();
    return true;
}

QString SyncProfiles::uniqueId(const QString &name) const {
    QString base = name.toLower();
    base.replace(QRegularExpression("[^a-z0-9]+"), "-");
    base.remove(QRegularExpression("^-+|-+$"));
    if (base.isEmpty()) base = "profile";
    QString id = base;
    for (int i = 2; indexOf(id) >= 0; ++i) id = base + "-" + QString::number(i);
    return id;
}

QString SyncProfiles::create(const QString &nameIn) {
    QString name = nameIn.trimmed().isEmpty() ? tr("New profile") : nameIn.trimmed();
    const QString base = name;
    for (int i = 2; !find(name).isEmpty(); ++i) name = QStringLiteral("%1 %2").arg(base).arg(i);
    QJsonObject p = profile(m_active);
    p["id"] = uniqueId(name);
    p["name"] = name;
    p["apps"] = QJsonArray{};
    m_list << p;
    save();
    emit listChanged();
    return p.value("id").toString();
}

void SyncProfiles::remove(const QString &id) {
    const int i = indexOf(id);
    if (i < 0 || m_list.size() < 2) return;   // there is always one to use
    if (m_ruleProfile == id) { m_ruleProfile.clear(); m_ruleNote.clear(); emit ruleChanged(); }
    if (m_ruleReturnTo == id) m_ruleReturnTo.clear();
    m_list.removeAt(i);
    m_running.remove(id);
    if (id == m_active) {
        m_active = m_list.first().toObject().value("id").toString();
        apply();
        emit activeChanged();
    }
    save();
    rebuildRuleNames();
    emit listChanged();
}

QString SyncProfiles::update(const QString &id, const QVariantMap &fields) {
    return update(id, QJsonObject::fromVariantMap(fields));
}

QString SyncProfiles::update(const QString &id, const QJsonObject &fields) {
    const int i = indexOf(id);
    if (i < 0) return tr("No profile \"%1\"").arg(id);
    QJsonObject p = m_list[i].toObject();
    QJsonObject settings = p.value("settings").toObject();
    for (auto it = fields.begin(); it != fields.end(); ++it) {
        const QString k = it.key();
        if (k == "id" || k == "active") continue;   // read back from GET; harmless to send again
        if (k == "name") {
            const QString n = it.value().toString().trimmed();
            if (n.isEmpty()) return tr("\"name\" can't be empty");
            const QString other = find(n);
            if (!other.isEmpty() && other != id) return tr("There is already a profile called \"%1\"").arg(n);
            p["name"] = n;
        } else if (k == "apps") {
            QStringList apps = it.value().isString() ? it.value().toString().split(',') : it.value().toVariant().toStringList();
            for (QString &a : apps) a = a.trimmed();
            apps.removeAll(QString());
            apps.removeDuplicates();
            p["apps"] = QJsonArray::fromStringList(apps);
        } else if (k == "lights") {
            if (!it.value().isArray()) return tr("\"lights\" must be a list of light ids (empty = every light that follows the screen)");
            QStringList ids;
            for (const QJsonValue &v : it.value().toArray()) {
                const QString l = v.toString();
                if (m_devices->byId(l)) { ids << l; continue; }
                const QList<Device *> found = m_devices->match(l);
                if (l.isEmpty() || found.isEmpty()) return tr("No light matches \"%1\"").arg(l);
                for (Device *d : found) ids << d->id();
            }
            ids.removeDuplicates();
            p["lights"] = QJsonArray::fromStringList(ids);
        } else if (k == "settings" && it.value().isObject()) {
            const QJsonObject s = it.value().toObject();
            for (auto st = s.begin(); st != s.end(); ++st) {
                if (!kSettings.contains(st.key())) return tr("Unknown setting \"%1\"").arg(st.key());
                if (!st.value().isDouble()) return tr("\"%1\" must be a number").arg(st.key());
                settings[st.key()] = st.value();
            }
        } else if (kSettings.contains(k)) {
            if (!it.value().isDouble()) return tr("\"%1\" must be a number").arg(k);
            settings[k] = it.value();
        } else {
            return tr("Unknown field \"%1\"").arg(k);
        }
    }
    p["settings"] = clampSettings(settings);
    if (p == m_list[i].toObject()) return {};
    m_list[i] = p;
    save();
    rebuildRuleNames();
    if (id == m_active) apply();
    emit listChanged();
    return {};
}

void SyncProfiles::rebuildRuleNames() {
    m_ruleNames.clear();
    for (const QJsonValue &v : m_list) {
        const QJsonObject p = v.toObject();
        QStringList names;
        for (const QString &a : p.value("apps").toVariant().toStringList()) names << processNamesFor(a);
        names.removeAll(QString());
        names.removeDuplicates();
        if (!names.isEmpty()) m_ruleNames.insert(p.value("id").toString(), names);
    }
    // nothing to watch: no /proc reads at all
    if (m_ruleNames.isEmpty()) m_rules.stop();
    else if (!m_rules.isActive()) m_rules.start();
}

void SyncProfiles::checkRules() {
    const Processes procs = runningProcesses();
    QSet<QString> now;
    QHash<QString, QString> why;
    for (const QJsonValue &v : m_list) {
        const QString id = v.toObject().value("id").toString();
        for (const QString &n : m_ruleNames.value(id))
            if (isRunning(procs, n)) { now.insert(id); why.insert(id, n); break; }
    }
    const QSet<QString> was = m_running;
    m_running = now;

    if (!m_ruleProfile.isEmpty() && !now.contains(m_ruleProfile)) {   // the app has quit
        const QString back = m_ruleReturnTo;
        const bool stopSync = m_ruleStarted;
        m_ruleProfile.clear();
        m_ruleReturnTo.clear();
        m_ruleStarted = false;
        m_ruleNote.clear();
        emit ruleChanged();
        if (stopSync) m_engine->stop();
        switchTo(back, true);
    }
    if (!m_ruleProfile.isEmpty()) return;
    // only an app that has just started switches; one that was already running when the person
    // chose something else by hand does not take over again
    for (const QJsonValue &v : m_list) {
        const QString id = v.toObject().value("id").toString();
        if (!now.contains(id) || was.contains(id)) continue;
        m_ruleReturnTo = m_active;
        switchTo(id, true);
        m_ruleProfile = id;
        m_ruleStarted = !m_engine->active();
        if (m_ruleStarted) m_engine->start();
        m_ruleNote = tr("%1 is running, so the %2 profile is in use").arg(why.value(id), activeName());
        emit ruleChanged();
        break;
    }
}
