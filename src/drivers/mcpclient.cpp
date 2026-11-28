#include <QPointer>
#include "mcpclient.h"
#include "core/config.h"
#include <QJsonArray>
#include <QJsonDocument>
#include <QNetworkReply>
#include <QRegularExpression>

namespace {
const char *kProtocol = "2025-06-18";

// Home Assistant's light intents take colour names, not RGB values
QString nearestColorName(const QColor &c) {
    static const QList<QPair<const char *, QColor>> names = {
        {"red", QColor(255, 0, 0)}, {"orange", QColor(255, 140, 0)}, {"yellow", QColor(255, 220, 0)}, {"green", QColor(0, 200, 60)},
        {"cyan", QColor(0, 220, 255)}, {"blue", QColor(0, 60, 255)}, {"purple", QColor(140, 40, 220)}, {"magenta", QColor(255, 0, 200)},
        {"pink", QColor(255, 105, 180)}, {"white", QColor(255, 255, 255)}};
    QString best = "white";
    int bestD = INT_MAX;
    for (const auto &n : names) {
        const int d = (c.red() - n.second.red()) * (c.red() - n.second.red()) + (c.green() - n.second.green()) * (c.green() - n.second.green())
                    + (c.blue() - n.second.blue()) * (c.blue() - n.second.blue());
        if (d < bestD) { bestD = d; best = n.first; }
    }
    return best;
}
}

McpDevice::McpDevice(McpDriver *drv, const QString &uid) : Device(drv, uid) {}

void McpDevice::sendPower(bool on) { if (server) server->setLight(this, {{"on", on}}); }
void McpDevice::sendBrightness(int v) { if (server) server->setLight(this, {{"brightness", v}}); }
void McpDevice::sendColor(const QColor &c) { if (server) server->setLight(this, {{"color", c.name()}}); }
void McpDevice::sendColorTemp(int k) { if (server) server->setLight(this, {{"color_temp_kelvin", k}}); }

void McpDevice::restore(const Snapshot &s) {
    if (!s.known || !server) return;
    QJsonObject ch{{"on", s.on}};
    if (s.on && canDim()) ch["brightness"] = s.brightness;
    if (s.on && s.colorTemp > 0 && canTemp()) ch["color_temp_kelvin"] = s.colorTemp;
    else if (s.on && canColor()) ch["color"] = s.color.name();
    enqueue("restore", [this, ch] { if (server) server->setLight(this, ch); }, 400, false);
}

McpServer::McpServer(McpDriver *drv, const QString &n, const QString &u, const QString &t)
    : QObject(drv), name(n), url(u), token(t), m_drv(drv) {}

void McpServer::setStatus(const QString &s) {
    if (s == status) return;
    status = s;
    m_drv->serverChanged();
}

void McpServer::rpc(const QString &method, const QJsonObject &params, std::function<void(bool, const QJsonObject &, const QString &)> done) {
    const int id = m_nextId++;
    QNetworkRequest req{QUrl(url)};
    req.setTransferTimeout(10000);
    req.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");
    req.setRawHeader("Accept", "application/json, text/event-stream");
    req.setRawHeader("MCP-Protocol-Version", kProtocol);
    if (!token.isEmpty()) req.setRawHeader("Authorization", "Bearer " + token.toUtf8());
    if (!sessionId.isEmpty()) req.setRawHeader("Mcp-Session-Id", sessionId.toUtf8());
    const QByteArray body = QJsonDocument(QJsonObject{{"jsonrpc", "2.0"}, {"id", id}, {"method", method}, {"params", params}}).toJson(QJsonDocument::Compact);
    QNetworkReply *r = m_drv->http()->post(req, body);
    QPointer<McpServer> self(this);
    connect(r, &QNetworkReply::finished, this, [self, r, id, done] {
        r->deleteLater();
        if (!self) return;
        const QByteArray sid = r->rawHeader("Mcp-Session-Id");
        if (!sid.isEmpty()) self->sessionId = QString::fromUtf8(sid);
        const int status = r->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const QByteArray data = r->readAll();
        if (r->error() != QNetworkReply::NoError) {
            done(false, {}, status == 401 || status == 403 ? tr("the server refused the access token") : status == 404 && !self->sessionId.isEmpty()
                                ? tr("session expired") : r->errorString());
            return;
        }
        // the reply is either one JSON object or an event stream carrying it
        QJsonObject msg;
        if (r->header(QNetworkRequest::ContentTypeHeader).toString().contains("event-stream")) {
            for (const QByteArray &line : data.split('\n')) {
                if (!line.startsWith("data:")) continue;
                const QJsonObject m = QJsonDocument::fromJson(line.mid(5).trimmed()).object();
                if (m.value("id").toInt(-1) == id) msg = m;
            }
        } else {
            msg = QJsonDocument::fromJson(data).object();
        }
        if (msg.contains("error")) done(false, {}, msg.value("error").toObject().value("message").toString());
        else done(!msg.isEmpty(), msg.value("result").toObject(), msg.isEmpty() ? tr("no reply") : QString());
    });
}

void McpServer::notify(const QString &method) {
    QNetworkRequest req{QUrl(url)};
    req.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");
    req.setRawHeader("Accept", "application/json, text/event-stream");
    req.setRawHeader("MCP-Protocol-Version", kProtocol);
    if (!token.isEmpty()) req.setRawHeader("Authorization", "Bearer " + token.toUtf8());
    if (!sessionId.isEmpty()) req.setRawHeader("Mcp-Session-Id", sessionId.toUtf8());
    QNetworkReply *r = m_drv->http()->post(req, QJsonDocument(QJsonObject{{"jsonrpc", "2.0"}, {"method", method}}).toJson(QJsonDocument::Compact));
    connect(r, &QNetworkReply::finished, r, &QObject::deleteLater);
}

void McpServer::connectNow() {
    m_ready = false;
    sessionId.clear();
    setStatus(tr("Connecting…"));
    QPointer<McpServer> self(this);
    const QJsonObject params{{"protocolVersion", kProtocol}, {"capabilities", QJsonObject{}},
                             {"clientInfo", QJsonObject{{"name", "tuxrgb"}, {"version", TUXRGB_VERSION}}}};
    rpc("initialize", params, [self](bool ok, const QJsonObject &res, const QString &err) {
        if (!self) return;
        if (!ok) { self->setStatus(tr("Can't connect: %1").arg(err)); return; }
        if (res.value("_meta").toObject().value("tuxrgb/instance").toString() == self->m_drv->instanceId()) {
            self->setStatus(tr("This is this TuxRGB itself, so it was not added."));
            return;
        }
        self->notify("notifications/initialized");
        self->rpc("tools/list", {}, [self](bool ok, const QJsonObject &res, const QString &err) {
            if (!self) return;
            if (!ok) { self->setStatus(tr("Can't list tools: %1").arg(err)); return; }
            self->tools.clear();
            for (const QJsonValue &t : res.value("tools").toArray()) self->tools << t.toObject().value("name").toString();
            if (self->tools.contains("list_lights") && self->tools.contains("set_light")) self->profile = "tuxrgb";
            else if (self->tools.contains("HassTurnOn") && self->tools.contains("GetLiveContext")) self->profile = "homeassistant";
            else self->profile.clear();
            self->m_ready = !self->profile.isEmpty();
            self->setStatus(self->m_ready ? tr("Connected (%1).").arg(self->profile == "tuxrgb" ? "TuxRGB" : "Home Assistant")
                                          : tr("Connected, but it has no light tools TuxRGB knows (%n tool(s)).", "", int(self->tools.size())));
            if (self->m_ready) self->poll();
        });
    });
}

void McpServer::callTool(const QString &tool, const QJsonObject &args, std::function<void(bool, const QJsonObject &)> done) {
    QPointer<McpServer> self(this);
    rpc("tools/call", {{"name", tool}, {"arguments", args}}, [self, done](bool ok, const QJsonObject &res, const QString &err) {
        if (!self) return;
        if (!ok && err == tr("session expired")) { self->connectNow(); }
        if (done) done(ok && !res.value("isError").toBool(), res);
    });
}

void McpServer::poll() {
    if (!m_ready) { if (status.startsWith(tr("Can't"))) connectNow(); return; }
    if (m_polling) return;
    m_polling = true;
    QPointer<McpServer> self(this);
    if (profile == "tuxrgb") {
        callTool("list_lights", {}, [self](bool ok, const QJsonObject &res) {
            if (!self) return;
            self->m_polling = false;
            if (ok) self->applyTuxRgb(res);
        });
    } else {
        callTool("GetLiveContext", {}, [self](bool ok, const QJsonObject &res) {
            if (!self) return;
            self->m_polling = false;
            if (!ok) return;
            QString text;
            for (const QJsonValue &c : res.value("content").toArray()) text += c.toObject().value("text").toString();
            self->applyHomeAssistant(text);
        });
    }
}

void McpServer::applyTuxRgb(const QJsonObject &res) {
    QJsonArray lights = res.value("structuredContent").toObject().value("lights").toArray();
    if (lights.isEmpty())
        for (const QJsonValue &c : res.value("content").toArray())
            lights = QJsonDocument::fromJson(c.toObject().value("text").toString().toUtf8()).object().value("lights").toArray();
    for (const QJsonValue &v : lights) {
        const QJsonObject l = v.toObject();
        if (l.value("brand").toString() == "mcp") continue;   // don't chain through a third server
        McpDevice *d = m_drv->ensureDevice(this, l.value("id").toString());
        if (!d) continue;
        int caps = Device::Power;
        const QStringList c = l.value("capabilities").toVariant().toStringList();
        if (c.contains("brightness")) caps |= Device::Dim;
        if (c.contains("color")) caps |= Device::Color;
        if (c.contains("color_temp")) caps |= Device::Temp;
        d->setCaps(caps);
        d->setModel(l.value("name").toString(), l.value("brand_title").toString());
        if (!l.value("online").toBool()) { d->reportOnline(false); continue; }
        d->reportState(l.value("on").toBool(), l.value("brightness").toInt(), QColor(l.value("color").toString()), l.value("color_temp_kelvin").toInt());
    }
}

void McpServer::applyHomeAssistant(const QString &text) {
    // GetLiveContext returns a YAML-like overview: "- names: Desk lamp\n  domain: light\n  state: 'on'..."
    const QStringList blocks = text.split(QRegularExpression("\\n(?=- names:)"));
    for (const QString &b : blocks) {
        const auto field = [&](const QString &key) {
            const auto m = QRegularExpression("(?m)^\\s*-?\\s*" + key + ":\\s*'?([^'\\n]*)'?").match(b);
            return m.hasMatch() ? m.captured(1).trimmed() : QString();
        };
        if (field("domain") != "light") continue;
        const QString nameField = field("names").section(',', 0, 0).trimmed();
        if (nameField.isEmpty()) continue;
        McpDevice *d = m_drv->ensureDevice(this, nameField);
        if (!d) continue;
        d->setCaps(Device::Power | Device::Dim | Device::Color);
        d->setModel(nameField, "Home Assistant (MCP)");
        const QString bri = field("brightness");
        d->reportState(field("state") == "on", bri.isEmpty() ? d->brightness() : bri.toInt(), QColor(), 0);
    }
}

void McpServer::setLight(McpDevice *d, const QJsonObject &ch) {
    if (!m_ready) return;
    if (profile == "tuxrgb") {
        QJsonObject args = ch;
        args["light"] = d->remoteId;
        callTool("set_light", args);
        return;
    }
    const QJsonObject target{{"name", d->remoteId}, {"domain", QJsonArray{"light"}}};
    if (ch.contains("on") && !ch.value("on").toBool()) { callTool("HassTurnOff", target); return; }
    QJsonObject set{{"name", d->remoteId}};
    if (ch.contains("brightness")) set["brightness"] = ch.value("brightness").toInt();
    if (ch.contains("color")) set["color"] = nearestColorName(QColor(ch.value("color").toString()));
    if (set.size() > 1) callTool("HassLightSet", set);
    else callTool("HassTurnOn", target);
}

McpDriver::McpDriver(DeviceManager *mgr) : Driver(mgr) {}

QString McpDriver::instanceId() const { return config()->value("instanceId").toString(); }

void McpDriver::start() {
    for (const QJsonValue &v : config()->section("mcp").value("servers").toArray()) {
        const QJsonObject s = v.toObject();
        auto *srv = new McpServer(this, s.value("name").toString(), s.value("url").toString(), s.value("token").toString());
        m_servers << srv;
        srv->connectNow();
    }
    emit serversChanged();
}

void McpDriver::save() {
    QJsonArray a;
    for (McpServer *s : m_servers) a << QJsonObject{{"name", s->name}, {"url", s->url}, {"token", s->token}};
    config()->setSection("mcp", {{"servers", a}});
    emit serversChanged();
}

QVariantList McpDriver::serversVariant() const {
    QVariantList l;
    for (McpServer *s : m_servers)
        l << QVariantMap{{"name", s->name}, {"url", s->url}, {"status", s->status}, {"tools", s->tools.size()}};
    return l;
}

void McpDriver::addServer(const QString &name, const QString &url, const QString &token) {
    const QString n = name.trimmed().isEmpty() ? QUrl(url).host() : name.trimmed();
    if (QUrl(url.trimmed()).scheme().isEmpty()) { setStatus(tr("Enter the full address, for example http://homeassistant.local:8123/api/mcp")); return; }
    removeServer(n);
    auto *srv = new McpServer(this, n, url.trimmed(), token.trimmed());
    m_servers << srv;
    save();
    srv->connectNow();
}

void McpDriver::removeServer(const QString &name) {
    for (int i = 0; i < m_servers.size(); ++i) {
        if (m_servers[i]->name != name) continue;
        McpServer *s = m_servers.takeAt(i);
        for (Device *d : m_mgr->devices())
            if (auto *md = qobject_cast<McpDevice *>(d); md && md->server == s) m_mgr->remove(md);
        s->deleteLater();
        save();
        return;
    }
}

void McpDriver::poll() { for (McpServer *s : m_servers) s->poll(); }

Device *McpDriver::restoreDevice(const QString &uid, const QJsonObject &saved) {
    auto *d = new McpDevice(this, uid);
    d->fromJson(saved);
    return d;
}

McpDevice *McpDriver::ensureDevice(McpServer *s, const QString &remoteId) {
    const QString uid = s->name + "~" + remoteId;
    auto *d = qobject_cast<McpDevice *>(findUid(uid));
    if (!d) {
        d = new McpDevice(this, uid);
        d->remoteId = remoteId;
        d->setAddress(s->url);
        d = qobject_cast<McpDevice *>(adopt(d));
        if (!d) return nullptr;
    }
    d->server = s;
    d->remoteId = remoteId;
    d->setNote(tr("Controlled through the MCP server “%1”.").arg(s->name));
    return d;
}
