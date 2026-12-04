#include "apiserver.h"
#include "lightjson.h"
#include "core/config.h"
#include "core/devicemanager.h"
#include "sync/syncengine.h"
#include <QDateTime>
#include <QJsonArray>
#include <QJsonDocument>
#include <QMessageAuthenticationCode>
#include <QNetworkInterface>
#include <QNetworkReply>
#include <QRandomGenerator>
#include <QUrl>
#include <QUuid>

namespace {
constexpr int kDefaultPort = 8780;

QString randomKey() {
    QByteArray raw(32, Qt::Uninitialized);
    QRandomGenerator::system()->fillRange(reinterpret_cast<quint32 *>(raw.data()), raw.size() / 4);
    return "trgb_" + QString::fromLatin1(raw.toBase64(QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals));
}

bool sameSecret(const QByteArray &a, const QByteArray &b) {   // constant time
    if (a.size() != b.size() || a.isEmpty()) return false;
    unsigned char diff = 0;
    for (int i = 0; i < a.size(); ++i) diff |= static_cast<unsigned char>(a[i] ^ b[i]);
    return diff == 0;
}

QJsonObject err(const QString &message) { return {{"error", message}}; }

QJsonValue parseBody(const QByteArray &body, bool *ok) {
    if (body.trimmed().isEmpty()) { *ok = true; return QJsonObject{}; }
    QJsonParseError pe;
    const QJsonDocument doc = QJsonDocument::fromJson(body, &pe);
    *ok = pe.error == QJsonParseError::NoError;
    return doc.isArray() ? QJsonValue(doc.array()) : QJsonValue(doc.object());
}
}

ApiServer::ApiServer(Config *config, DeviceManager *devices, SyncEngine *sync, QObject *parent)
    : QObject(parent), m_config(config), m_devices(devices), m_sync(sync), m_mcp(config, devices, sync) {
    connect(&m_http, &HttpServer::request, this, &ApiServer::onRequest);

    // light.changed is collected for a moment so a burst of updates becomes one event per light
    m_flush.setSingleShot(true);
    m_flush.setInterval(300);
    connect(&m_flush, &QTimer::timeout, this, [this] {
        const auto dirty = m_dirty;
        m_dirty.clear();
        for (Device *d : dirty) {
            if (!m_devices->devices().contains(d)) continue;
            // only real changes: a poll that reports the same state again is not an event
            const QJsonObject now = lightjson::light(d);
            const QByteArray digest = QJsonDocument(now).toJson(QJsonDocument::Compact);
            if (m_lastState.value(d->id()) == digest) continue;
            m_lastState.insert(d->id(), digest);
            emitEvent("light.changed", now);
        }
        const auto dirtyGroups = m_dirtyGroups;
        m_dirtyGroups.clear();
        for (const QString &id : dirtyGroups) {
            LightGroup *g = m_devices->groups()->byId(id);
            if (!g) continue;
            const QJsonObject now = lightjson::group(g);
            const QByteArray digest = QJsonDocument(now).toJson(QJsonDocument::Compact);
            if (m_lastState.value("group:" + id) == digest) continue;
            m_lastState.insert("group:" + id, digest);
            emitEvent("group.changed", now);
        }
    });
    connect(devices, &DeviceManager::deviceChanged, this, &ApiServer::lightChanged);
    GroupManager *groups = devices->groups();
    connect(groups, &GroupManager::groupChanged, this, [this](LightGroup *g) {
        m_dirtyGroups.insert(g->id());
        if (!m_flush.isActive()) m_flush.start();
    });
    connect(groups, &GroupManager::groupAdded, this, [this](LightGroup *g) {
        const QJsonObject now = lightjson::group(g);
        m_lastState.insert("group:" + g->id(), QJsonDocument(now).toJson(QJsonDocument::Compact));
        emitEvent("group.added", now);
    });
    connect(groups, &GroupManager::groupRemoved, this, [this](const QString &id, const QString &name) {
        m_dirtyGroups.remove(id);
        m_lastState.remove("group:" + id);
        emitEvent("group.removed", QJsonObject{{"id", id}, {"name", name}});
    });
    connect(sync->profiles(), &SyncProfiles::activeChanged, this, [this] {
        emitEvent("sync.profile", m_sync->profiles()->toJson(m_sync->profiles()->active()));
    });
    connect(devices, &DeviceManager::deviceAdded, this, [this](Device *d) {
        const QJsonObject now = lightjson::light(d);
        m_lastState.insert(d->id(), QJsonDocument(now).toJson(QJsonDocument::Compact));
        emitEvent("light.added", now);
    });
    connect(devices, &DeviceManager::deviceRemoved, this, [this](Device *d) {
        m_dirty.remove(d);
        m_lastState.remove(d->id());
        emitEvent("light.removed", QJsonObject{{"id", d->id()}, {"name", d->name()}});
    });
    connect(sync, &SyncEngine::stateChanged, this, [this] { emitEvent("sync.changed", lightjson::sync(m_sync, m_devices)); });
    m_syncSettingsTimer.setSingleShot(true);
    m_syncSettingsTimer.setInterval(400);
    connect(sync, &SyncEngine::settingsChanged, &m_syncSettingsTimer, qOverload<>(&QTimer::start));
    connect(&m_syncSettingsTimer, &QTimer::timeout, this, [this] {
        emitEvent("sync.settings", lightjson::sync(m_sync, m_devices).value("settings").toObject());
    });

    m_keepAlive.setInterval(20000);
    connect(&m_keepAlive, &QTimer::timeout, this, [this] {
        m_streams.removeAll(nullptr);
        for (auto &s : m_streams) s->sendComment("keep-alive");
    });
    m_keepAlive.start();
}

QStringList ApiServer::eventNames() {
    return {"light.changed", "light.added", "light.removed", "sync.changed", "sync.settings",
            "group.changed", "group.added", "group.removed", "sync.profile"};
}

void ApiServer::start() {
    QJsonObject s = m_config->section("api");
    bool dirty = false;
    if (s.value("key").toString().isEmpty()) { s["key"] = randomKey(); dirty = true; }
    if (!s.contains("enabled")) { s["enabled"] = true; dirty = true; }
    if (!s.contains("lan")) { s["lan"] = true; dirty = true; }
    if (!s.contains("port")) { s["port"] = kDefaultPort; dirty = true; }
    if (dirty) m_config->setSection("api", s);
    if (m_config->value("instanceId").toString().isEmpty())
        m_config->setValue("instanceId", QUuid::createUuid().toString(QUuid::WithoutBraces));
    if (dirty) m_config->saveNow();
    restart();
}

void ApiServer::restart() {
    m_http.close();
    m_streams.clear();
    if (!enabled()) {
        m_status = tr("Off");
    } else if (m_http.listen(lanAccess() ? QHostAddress::Any : QHostAddress::LocalHost, quint16(port()))) {
        m_status = lanAccess() ? tr("Listening on the home network") : tr("Listening on this computer only");
        qInfo().noquote() << QStringLiteral("API: http://%1:%2/api/v1 and /mcp").arg(lanAccess() ? "0.0.0.0" : "127.0.0.1").arg(port());
    } else {
        m_status = tr("Can't listen on port %1: %2").arg(port()).arg(m_http.errorString());
        qWarning().noquote() << "API:" << m_status;
    }
    emit changed();
}

bool ApiServer::enabled() const { return m_config->section("api").value("enabled").toBool(true); }
bool ApiServer::lanAccess() const { return m_config->section("api").value("lan").toBool(true); }
int ApiServer::port() const { return m_config->section("api").value("port").toInt(kDefaultPort); }
QString ApiServer::key() const { return m_config->section("api").value("key").toString(); }

void ApiServer::setEnabled(bool v) {
    if (v == enabled()) return;
    QJsonObject s = m_config->section("api");
    s["enabled"] = v;
    m_config->setSection("api", s);
    restart();
}
void ApiServer::setLanAccess(bool v) {
    if (v == lanAccess()) return;
    QJsonObject s = m_config->section("api");
    s["lan"] = v;
    m_config->setSection("api", s);
    restart();
}
void ApiServer::setPort(int p) {
    if (p < 1024 || p > 65535 || p == port()) return;
    QJsonObject s = m_config->section("api");
    s["port"] = p;
    m_config->setSection("api", s);
    restart();
}

QString ApiServer::newKey() {
    QJsonObject s = m_config->section("api");
    s["key"] = randomKey();
    m_config->setSection("api", s);
    m_config->saveNow();
    // streams opened with the old key end now
    for (auto &c : m_streams)
        if (c) c->deleteLater();
    m_streams.clear();
    emit changed();
    return key();
}

QString ApiServer::lanAddress() {
    for (const QNetworkInterface &iface : QNetworkInterface::allInterfaces()) {
        const auto f = iface.flags();
        if (!(f & QNetworkInterface::IsUp) || (f & QNetworkInterface::IsLoopBack) || iface.type() == QNetworkInterface::Virtual) continue;
        if (iface.name().startsWith("docker") || iface.name().startsWith("br-") || iface.name().startsWith("veth") || iface.name().startsWith("virbr")) continue;
        for (const QNetworkAddressEntry &e : iface.addressEntries())
            if (e.ip().protocol() == QAbstractSocket::IPv4Protocol && !e.ip().isLinkLocal()) return e.ip().toString();
    }
    return {};
}

QString ApiServer::localUrl() const { return QStringLiteral("http://127.0.0.1:%1").arg(port()); }
QString ApiServer::lanUrl() const {
    const QString a = lanAddress();
    return lanAccess() && !a.isEmpty() ? QStringLiteral("http://%1:%2").arg(a).arg(port()) : QString();
}

bool ApiServer::authorized(const HttpRequest &r) const {
    const QByteArray want = key().toUtf8();
    QByteArray got = r.header("x-api-key");
    const QByteArray auth = r.header("authorization");
    if (got.isEmpty() && auth.toLower().startsWith("bearer ")) got = auth.mid(7).trimmed();
    // browsers can't set headers on an EventSource, so the event stream also takes ?key=
    if (got.isEmpty() && r.method == "GET" && r.path == "/api/v1/events") got = r.query.queryItemValue("key", QUrl::FullyDecoded).toUtf8();
    return sameSecret(got, want);
}

QList<QPair<QByteArray, QByteArray>> ApiServer::cors(const HttpRequest &r) const {
    if (r.header("origin").isEmpty()) return {};
    return {{"Access-Control-Allow-Origin", "*"},
            {"Access-Control-Allow-Headers", "Authorization, X-API-Key, Content-Type, Mcp-Session-Id, MCP-Protocol-Version"},
            {"Access-Control-Allow-Methods", "GET, POST, PATCH, DELETE, OPTIONS"},
            {"Access-Control-Expose-Headers", "Mcp-Session-Id"}};
}

QJsonObject ApiServer::api() const {
    return {{"name", "TuxRGB"}, {"version", TUXRGB_VERSION}, {"instance", m_config->value("instanceId").toString()},
            {"lights", m_devices->count()}, {"events", QJsonArray::fromStringList(eventNames())},
            {"endpoints", QJsonArray{"GET /api/v1/lights", "GET|PATCH /api/v1/lights/{id}", "POST /api/v1/lights/{id}/identify", "GET /api/v1/lights/{id}/scenes",
                                     "POST /api/v1/scan", "GET|PATCH /api/v1/sync", "POST /api/v1/sync/start|stop|toggle",
                                     "GET|PUT /api/v1/sync/profile", "GET|POST /api/v1/groups",
                                     "GET|PATCH|DELETE /api/v1/groups/{id}", "GET|POST /api/v1/profiles",
                                     "GET|PATCH|DELETE /api/v1/profiles/{id}", "GET /api/v1/events", "POST /mcp"}}};
}

void ApiServer::onRequest(HttpConnection *c, const HttpRequest &r) {
    const auto h = cors(r);
    if (r.method == "OPTIONS") { c->respond(204, {}, {}, h); return; }
    if (!authorized(r)) {
        auto extra = h;
        extra.append(qMakePair(QByteArray("WWW-Authenticate"), QByteArray("Bearer realm=\"TuxRGB\"")));
        c->respondJson(401, err("Missing or wrong API key. Find it in TuxRGB, Settings → API, or run: tuxrgb api-key"), extra);
        return;
    }
    QString path = r.path;
    while (path.size() > 1 && path.endsWith('/')) path.chop(1);

    if (path == "/mcp") { routeMcp(c, r); return; }
    if (path == "/api/v1" || path == "/api") {
        if (r.method != "GET") { c->respondJson(405, err("Use GET"), h); return; }
        c->respondJson(200, api(), h);
        return;
    }
    if (path == "/api/v1/lights" || path.startsWith("/api/v1/lights/")) {
        routeLights(c, r, path.mid(QStringLiteral("/api/v1/lights").size() + 1));
        return;
    }
    if (path == "/api/v1/sync" || path.startsWith("/api/v1/sync/")) {
        routeSync(c, r, path.mid(QStringLiteral("/api/v1/sync").size() + 1));
        return;
    }
    if (path == "/api/v1/groups" || path.startsWith("/api/v1/groups/")) {
        routeGroups(c, r, path.mid(QStringLiteral("/api/v1/groups").size() + 1));
        return;
    }
    if (path == "/api/v1/profiles" || path.startsWith("/api/v1/profiles/")) {
        routeProfiles(c, r, path.mid(QStringLiteral("/api/v1/profiles").size() + 1));
        return;
    }
    if (path == "/api/v1/scan") {
        if (r.method != "POST") { c->respondJson(405, err("Use POST"), h); return; }
        m_devices->scan();
        c->respondJson(202, QJsonObject{{"scanning", true}}, h);
        return;
    }
    if (path == "/api/v1/events") {
        if (r.method != "GET") { c->respondJson(405, err("Use GET"), h); return; }
        c->beginStream(h);
        m_streams << c;
        // start with the current state, so a client needs no separate request
        QJsonArray lights;
        for (Device *d : m_devices->devices()) lights << lightjson::light(d);
        c->sendEvent("hello", QJsonDocument(QJsonObject{{"lights", lights}, {"sync", lightjson::sync(m_sync, m_devices)}})
                                  .toJson(QJsonDocument::Compact));
        return;
    }
    c->respondJson(404, err("Not found. GET /api/v1 lists the endpoints."), h);
}

void ApiServer::routeLights(HttpConnection *c, const HttpRequest &r, const QString &restIn) {
    const auto h = cors(r);
    QString rest = restIn;
    if (rest.isEmpty()) {
        if (r.method != "GET") { c->respondJson(405, err("Use GET, or PATCH /api/v1/lights/{id}"), h); return; }
        const QString filter = r.query.queryItemValue("light", QUrl::FullyDecoded);
        QJsonArray arr;
        for (Device *d : filter.isEmpty() ? m_devices->devices() : m_devices->match(filter)) arr << lightjson::light(d);
        c->respondJson(200, QJsonObject{{"lights", arr}}, h);
        return;
    }
    bool identify = false, scenes = false;
    if (rest.endsWith("/identify")) { identify = true; rest.chop(9); }
    else if (rest.endsWith("/scenes")) { scenes = true; rest.chop(7); }
    const QString needle = QUrl::fromPercentEncoding(rest.toUtf8());   // ids contain '/', sent raw or as %2F
    QList<Device *> list;
    if (Device *d = m_devices->byId(needle)) list << d;
    else list = m_devices->match(needle);
    if (list.isEmpty()) { c->respondJson(404, err(QStringLiteral("No light matches \"%1\"").arg(needle)), h); return; }

    if (identify) {
        if (r.method != "POST") { c->respondJson(405, err("Use POST"), h); return; }
        for (Device *d : list) m_sync->identify(d);
        c->respondJson(202, QJsonObject{{"identifying", int(list.size())}}, h);
        return;
    }
    if (scenes) {
        if (r.method != "GET") { c->respondJson(405, err("Use GET; start a scene with PATCH {\"scene\": id}"), h); return; }
        if (list.size() == 1) { c->respondJson(200, lightjson::scenes(list.first()), h); return; }
        QJsonArray arr;
        for (Device *d : list) arr << lightjson::scenes(d);
        c->respondJson(200, QJsonObject{{"lights", arr}}, h);
        return;
    }
    if (r.method == "GET") {
        if (list.size() == 1) c->respondJson(200, lightjson::light(list.first()), h);
        else {
            QJsonArray arr;
            for (Device *d : list) arr << lightjson::light(d);
            c->respondJson(200, QJsonObject{{"lights", arr}}, h);
        }
        return;
    }
    if (r.method != "PATCH" && r.method != "POST" && r.method != "PUT") { c->respondJson(405, err("Use GET or PATCH"), h); return; }
    bool ok = false;
    const QJsonValue body = parseBody(r.body, &ok);
    if (!ok || !body.isObject()) { c->respondJson(400, err("The body must be a JSON object"), h); return; }
    const QJsonObject change = body.toObject();
    if (change.isEmpty()) { c->respondJson(400, err("Nothing to change: give on, brightness, color, color_temp_kelvin or scene"), h); return; }
    if (const QString e = lightjson::validateChange(change); !e.isEmpty()) { c->respondJson(400, err(e), h); return; }
    QJsonArray done, problems;
    for (Device *d : list) {
        const QString e = lightjson::applyChange(d, change);
        if (e.isEmpty()) done << lightjson::light(d);
        else problems << QJsonObject{{"id", d->id()}, {"error", e}};
    }
    QJsonObject out{{"lights", done}};
    if (!problems.isEmpty()) out["skipped"] = problems;
    c->respondJson(done.isEmpty() ? 409 : 200, out, h);
}

void ApiServer::routeSync(HttpConnection *c, const HttpRequest &r, const QString &rest) {
    const auto h = cors(r);
    if (rest.isEmpty()) {
        if (r.method == "GET") { c->respondJson(200, lightjson::sync(m_sync, m_devices), h); return; }
        if (r.method == "PATCH" || r.method == "POST") {
            bool ok = false;
            const QJsonValue body = parseBody(r.body, &ok);
            if (!ok || !body.isObject()) { c->respondJson(400, err("The body must be a JSON object"), h); return; }
            QJsonObject settings = body.toObject();
            // {"active": true} starts or stops, {"profile": "game"} switches; anything else is a setting
            const QJsonValue active = settings.take("active");
            const QString profile = settings.take("profile").toString();
            if (!profile.isEmpty() && !m_sync->profiles()->activate(profile)) {
                c->respondJson(404, err(QStringLiteral("No profile \"%1\"").arg(profile)), h);
                return;
            }
            if (const QString e = lightjson::applySyncSettings(m_sync, settings); !e.isEmpty()) { c->respondJson(400, err(e), h); return; }
            if (active.isBool()) active.toBool() ? m_sync->start() : m_sync->stop();
            c->respondJson(200, lightjson::sync(m_sync, m_devices), h);
            return;
        }
        c->respondJson(405, err("Use GET or PATCH"), h);
        return;
    }
    SyncProfiles *profiles = m_sync->profiles();
    if (rest == "profile" && r.method == "GET") { c->respondJson(200, profiles->toJson(profiles->active()), h); return; }
    if (r.method != "POST" && !(rest == "profile" && (r.method == "PUT" || r.method == "PATCH"))) {
        c->respondJson(405, err(rest == "profile" ? "Use GET or PUT" : "Use POST"), h);
        return;
    }
    // start and profile take {"profile": "<id or name>"}
    bool ok = false;
    const QJsonValue body = parseBody(r.body, &ok);
    if (!ok || !body.isObject()) { c->respondJson(400, err("The body must be a JSON object"), h); return; }
    const QString profile = body.toObject().value("profile").toString();
    if (rest == "profile" && profile.isEmpty()) { c->respondJson(400, err("Give {\"profile\": \"<id or name>\"}"), h); return; }
    if (!profile.isEmpty() && profiles->find(profile).isEmpty()) {
        c->respondJson(404, err(QStringLiteral("No profile \"%1\". GET /api/v1/profiles lists them.").arg(profile)), h);
        return;
    }
    if (rest == "start") profiles->start(profile);
    else if (rest == "profile") profiles->activate(profile);
    else if (rest == "stop") m_sync->stop();
    else if (rest == "toggle") m_sync->toggle();
    else { c->respondJson(404, err("Use /sync/start, /sync/stop, /sync/toggle or /sync/profile"), h); return; }
    c->respondJson(200, lightjson::sync(m_sync, m_devices), h);
}

namespace {
// Light ids for a group: each entry is a light id or anything a light can be matched by.
QStringList resolveMembers(DeviceManager *mgr, const QJsonValue &v, QString *error) {
    if (!v.isArray()) { *error = "\"members\" must be a list of light ids"; return {}; }
    QStringList ids;
    for (const QJsonValue &m : v.toArray()) {
        const QString s = m.toString().trimmed();
        if (Device *d = mgr->byId(s)) { ids << d->id(); continue; }
        const QList<Device *> found = s.isEmpty() ? QList<Device *>() : mgr->match(s);
        if (found.isEmpty()) { *error = QStringLiteral("No light matches \"%1\"").arg(s); return {}; }
        for (Device *d : found) ids << d->id();
    }
    ids.removeDuplicates();
    return ids;
}
}

void ApiServer::routeGroups(HttpConnection *c, const HttpRequest &r, const QString &rest) {
    const auto h = cors(r);
    GroupManager *groups = m_devices->groups();
    bool ok = false;
    const QJsonValue body = parseBody(r.body, &ok);
    const bool writes = r.method == "POST" || r.method == "PATCH" || r.method == "PUT";
    if (writes && (!ok || !body.isObject())) { c->respondJson(400, err("The body must be a JSON object"), h); return; }
    QJsonObject change = body.toObject();

    if (rest.isEmpty()) {
        if (r.method == "GET") {
            QJsonArray arr;
            for (LightGroup *g : groups->groups()) arr << lightjson::group(g);
            c->respondJson(200, QJsonObject{{"groups", arr}}, h);
            return;
        }
        if (r.method != "POST") { c->respondJson(405, err("Use GET or POST"), h); return; }
        const QString name = change.value("name").toString().trimmed();
        if (name.isEmpty()) { c->respondJson(400, err("Give a \"name\""), h); return; }
        if (groups->find(name)) { c->respondJson(409, err(QStringLiteral("There is already a group called \"%1\"").arg(name)), h); return; }
        QString e;
        const QStringList members = change.contains("members") ? resolveMembers(m_devices, change.value("members"), &e) : QStringList();
        if (!e.isEmpty()) { c->respondJson(400, err(e), h); return; }
        c->respondJson(201, lightjson::group(groups->create(name, members)), h);
        return;
    }

    const QString needle = QUrl::fromPercentEncoding(rest.toUtf8());
    LightGroup *g = groups->find(needle);
    if (!g) { c->respondJson(404, err(QStringLiteral("No group \"%1\". GET /api/v1/groups lists them.").arg(needle)), h); return; }
    if (r.method == "GET") { c->respondJson(200, lightjson::group(g), h); return; }
    if (r.method == "DELETE") {
        const QString id = g->id();
        groups->remove(g);
        c->respondJson(200, QJsonObject{{"deleted", id}}, h);
        return;
    }
    if (!writes) { c->respondJson(405, err("Use GET, PATCH or DELETE"), h); return; }

    // name and members first, so a single request can rename, regroup and switch on
    const QJsonValue name = change.take("name"), members = change.take("members");
    if (!name.isUndefined()) {
        const QString n = name.toString().trimmed();
        if (n.isEmpty()) { c->respondJson(400, err("\"name\" can't be empty"), h); return; }
        if (LightGroup *other = groups->find(n); other && other != g) {
            c->respondJson(409, err(QStringLiteral("There is already a group called \"%1\"").arg(n)), h);
            return;
        }
    }
    QString e;
    const QStringList ids = members.isUndefined() ? QStringList() : resolveMembers(m_devices, members, &e);
    if (e.isEmpty() && !change.isEmpty()) e = lightjson::validateChange(change);
    if (!e.isEmpty()) { c->respondJson(400, err(e), h); return; }
    if (name.isUndefined() && members.isUndefined() && change.isEmpty()) {
        c->respondJson(400, err("Nothing to change: give name, members, on, brightness, color or color_temp_kelvin"), h);
        return;
    }
    if (!name.isUndefined()) g->setName(name.toString());
    if (!members.isUndefined()) g->setMembers(ids);
    QJsonObject out;
    int status = 200;
    if (!change.isEmpty()) {
        out = lightjson::applyGroupChange(g, change);
        if (out.value("lights").toArray().isEmpty()) status = 409;
    }
    out["group"] = lightjson::group(g);
    c->respondJson(status, out, h);
}

void ApiServer::routeProfiles(HttpConnection *c, const HttpRequest &r, const QString &rest) {
    const auto h = cors(r);
    SyncProfiles *profiles = m_sync->profiles();
    bool ok = false;
    const QJsonValue body = parseBody(r.body, &ok);
    const bool writes = r.method == "POST" || r.method == "PATCH" || r.method == "PUT";
    if (writes && (!ok || !body.isObject())) { c->respondJson(400, err("The body must be a JSON object"), h); return; }
    QJsonObject fields = body.toObject();

    if (rest.isEmpty()) {
        if (r.method == "GET") {
            QJsonArray arr;
            for (const QJsonValue &p : profiles->profiles()) arr << profiles->toJson(p.toObject().value("id").toString());
            c->respondJson(200, QJsonObject{{"active", profiles->active()}, {"profiles", arr}}, h);
            return;
        }
        if (r.method != "POST") { c->respondJson(405, err("Use GET or POST"), h); return; }
        // a new profile starts as a copy of the active one
        const QString name = fields.take("name").toString().trimmed();
        if (name.isEmpty()) { c->respondJson(400, err("Give a \"name\""), h); return; }
        if (!profiles->find(name).isEmpty()) { c->respondJson(409, err(QStringLiteral("There is already a profile called \"%1\"").arg(name)), h); return; }
        const QString id = profiles->create(name);
        if (const QString e = profiles->update(id, fields); !e.isEmpty()) {
            profiles->remove(id);
            c->respondJson(400, err(e), h);
            return;
        }
        c->respondJson(201, profiles->toJson(id), h);
        return;
    }

    const QString needle = QUrl::fromPercentEncoding(rest.toUtf8());
    const QString id = profiles->find(needle);
    if (id.isEmpty()) { c->respondJson(404, err(QStringLiteral("No profile \"%1\". GET /api/v1/profiles lists them.").arg(needle)), h); return; }
    if (r.method == "GET") { c->respondJson(200, profiles->toJson(id), h); return; }
    if (r.method == "DELETE") {
        if (profiles->profiles().size() < 2) { c->respondJson(409, err("The last profile can't be deleted"), h); return; }
        profiles->remove(id);
        c->respondJson(200, QJsonObject{{"deleted", id}}, h);
        return;
    }
    if (!writes) { c->respondJson(405, err("Use GET, PATCH or DELETE"), h); return; }
    if (const QString e = profiles->update(id, fields); !e.isEmpty()) { c->respondJson(400, err(e), h); return; }
    c->respondJson(200, profiles->toJson(id), h);
}

// MCP Streamable HTTP transport. Replies are always plain JSON (allowed by the spec); there are
// no server-initiated messages, so GET has no stream to offer.
void ApiServer::routeMcp(HttpConnection *c, const HttpRequest &r) {
    auto h = cors(r);
    if (r.method == "GET") { c->respondJson(405, err("This server sends no messages of its own; use POST"), h); return; }
    if (r.method == "DELETE") { c->respond(204, {}, {}, h); return; }
    if (r.method != "POST") { c->respondJson(405, err("Use POST"), h); return; }
    bool ok = false;
    const QJsonValue msg = parseBody(r.body, &ok);
    if (!ok) {
        c->respondJson(400, QJsonObject{{"jsonrpc", "2.0"}, {"id", QJsonValue::Null},
                                        {"error", QJsonObject{{"code", -32700}, {"message", "Parse error"}}}}, h);
        return;
    }
    QByteArray session;
    const QJsonValue reply = m_mcp.handle(msg, &session);
    if (!session.isEmpty()) h.append(qMakePair(QByteArray("Mcp-Session-Id"), session));
    if (reply.isUndefined()) c->respond(202, {}, "application/json", h);
    else c->respondJson(200, reply, h);
}

void ApiServer::lightChanged(Device *d) {
    m_dirty.insert(d);
    if (!m_flush.isActive()) m_flush.start();
}

void ApiServer::emitEvent(const QString &event, const QJsonObject &data) {
    const QJsonObject envelope{{"event", event}, {"time", QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs)},
                               {"instance", m_config->value("instanceId").toString()}, {"data", data}};
    const QByteArray body = QJsonDocument(envelope).toJson(QJsonDocument::Compact);
    m_streams.removeAll(nullptr);
    for (auto &s : m_streams) s->sendEvent(event.toUtf8(), body);
    const QJsonArray hooks = m_config->section("api").value("webhooks").toArray();
    for (int i = 0; i < hooks.size(); ++i) {
        const QJsonObject w = hooks[i].toObject();
        if (!w.value("enabled").toBool(true)) continue;
        const QStringList events = w.value("events").toVariant().toStringList();
        if (!events.isEmpty() && !events.contains(event)) continue;
        deliver(i, event, body, 0);
    }
}

void ApiServer::deliver(int index, const QString &event, const QByteArray &body, int attempt) {
    const QJsonObject w = m_config->section("api").value("webhooks").toArray().at(index).toObject();
    const QUrl url(w.value("url").toString());
    if (!url.isValid() || !(url.scheme() == "http" || url.scheme() == "https")) return;
    if (attempt == 0 && m_inFlight.value(index) >= 8) {   // the receiver is not keeping up: drop, don't pile up
        m_hookStatus[index] = tr("Too slow; some events were dropped");
        emit webhooksChanged();
        return;
    }
    QNetworkRequest req(url);
    req.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");
    req.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("TuxRGB/%1").arg(TUXRGB_VERSION));
    req.setRawHeader("X-TuxRGB-Event", event.toUtf8());
    req.setRawHeader("X-TuxRGB-Delivery", QUuid::createUuid().toByteArray(QUuid::WithoutBraces));
    const QByteArray secret = w.value("secret").toString().toUtf8();
    if (!secret.isEmpty())
        req.setRawHeader("X-TuxRGB-Signature-256",
                         "sha256=" + QMessageAuthenticationCode::hash(body, secret, QCryptographicHash::Sha256).toHex());
    req.setTransferTimeout(5000);
    ++m_inFlight[index];
    QNetworkReply *reply = m_nam.post(req, body);
    connect(reply, &QNetworkReply::finished, this, [this, reply, index, event, body, attempt, url] {
        reply->deleteLater();
        --m_inFlight[index];
        // the list may have changed while this was on its way
        if (m_config->section("api").value("webhooks").toArray().at(index).toObject().value("url").toString() != url.toString()) return;
        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const bool ok = reply->error() == QNetworkReply::NoError && status >= 200 && status < 300;
        const QString time = QTime::currentTime().toString("HH:mm:ss");
        m_hookStatus[index] = ok ? tr("%1: delivered %2 (%3)").arg(time, event).arg(status)
                                 : tr("%1: failed %2 (%3)").arg(time, event, status ? QString::number(status) : reply->errorString());
        emit webhooksChanged();
        if (!ok && attempt == 0 && (status == 0 || status >= 500))
            QTimer::singleShot(3000, this, [this, index, event, body] { deliver(index, event, body, 1); });
    });
}

QVariantList ApiServer::webhooksVariant() const {
    QVariantList out;
    const QJsonArray hooks = m_config->section("api").value("webhooks").toArray();
    for (int i = 0; i < hooks.size(); ++i) {
        const QJsonObject w = hooks[i].toObject();
        const QStringList ev = w.value("events").toVariant().toStringList();
        out << QVariantMap{{"url", w.value("url").toString()}, {"events", ev.isEmpty() ? tr("all events") : ev.join(", ")},
                           {"status", m_hookStatus.value(i, tr("No events sent yet"))}};
    }
    return out;
}

void ApiServer::addWebhook(const QString &urlText, const QString &events) {
    const QUrl url = QUrl::fromUserInput(urlText.trimmed());
    if (!url.isValid() || !(url.scheme() == "http" || url.scheme() == "https")) return;
    QStringList ev;
    for (const QString &e : events.split(',', Qt::SkipEmptyParts))
        if (eventNames().contains(e.trimmed())) ev << e.trimmed();
    QJsonObject s = m_config->section("api");
    QJsonArray hooks = s.value("webhooks").toArray();
    QByteArray raw(24, Qt::Uninitialized);
    QRandomGenerator::system()->fillRange(reinterpret_cast<quint32 *>(raw.data()), raw.size() / 4);
    hooks << QJsonObject{{"url", url.toString()}, {"events", QJsonArray::fromStringList(ev)}, {"enabled", true},
                         {"secret", QString::fromLatin1(raw.toBase64(QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals))}};
    s["webhooks"] = hooks;
    m_config->setSection("api", s);
    emit webhooksChanged();
}

void ApiServer::removeWebhook(int index) {
    QJsonObject s = m_config->section("api");
    QJsonArray hooks = s.value("webhooks").toArray();
    if (index < 0 || index >= hooks.size()) return;
    hooks.removeAt(index);
    s["webhooks"] = hooks;
    m_config->setSection("api", s);
    m_hookStatus.clear();
    m_inFlight.clear();
    emit webhooksChanged();
}

void ApiServer::testWebhook(int index) {
    const QJsonObject envelope{{"event", "ping"}, {"time", QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs)},
                               {"instance", m_config->value("instanceId").toString()}, {"data", QJsonObject{{"message", "Test from TuxRGB"}}}};
    deliver(index, "ping", QJsonDocument(envelope).toJson(QJsonDocument::Compact), 1);
}

QString ApiServer::webhookSecret(int index) const {
    return m_config->section("api").value("webhooks").toArray().at(index).toObject().value("secret").toString();
}
