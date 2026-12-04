#include "huescenes.h"
#include "hue.h"
#include "core/config.h"
#include "core/net.h"
#include <QJsonArray>
#include <QPointer>

HueScenes::HueScenes(HueDriver *hue) : QObject(hue), m_hue(hue) {
    // scenes change only when someone edits them in the Hue app, so once a minute is plenty
    m_timer.setInterval(60000);
    connect(&m_timer, &QTimer::timeout, this, &HueScenes::refresh);
    m_timer.start();
    QTimer::singleShot(2000, this, &HueScenes::refresh);
    m_assignTimer.setSingleShot(true);
    m_assignTimer.setInterval(300);
    connect(&m_assignTimer, &QTimer::timeout, this, &HueScenes::assign);
    // after pairing, the bridge's lights are read first; their scenes follow a moment later
    connect(hue, &HueDriver::bridgesChanged, this, [this] { QTimer::singleShot(1500, this, &HueScenes::refresh); });
    connect(hue->manager(), &DeviceManager::deviceAdded, this, [this](Device *d) { if (d->driver() == m_hue) m_assignTimer.start(); });
}

QHash<QString, HueScenes::Bridge> HueScenes::bridges() const {
    QHash<QString, Bridge> out;
    const QJsonObject s = m_hue->config()->section("hue").value("bridges").toObject();
    for (auto it = s.begin(); it != s.end(); ++it)
        out.insert(it.key(), {it.value().toObject().value("host").toString(), it.value().toObject().value("user").toString()});
    return out;
}

void HueScenes::refresh() {
    const auto all = bridges();
    bool dropped = false;
    for (const QString &id : m_scenes.keys())
        if (!all.contains(id)) { m_scenes.remove(id); dropped = true; }
    if (dropped) assign();
    QPointer<HueScenes> self(this);
    for (auto it = all.begin(); it != all.end(); ++it) {
        const QString id = it.key();
        const QUrl base = net::hostUrl(it->host).resolved(QUrl("/api/" + it->user + "/"));
        net::get(m_hue->http(), base.resolved(QUrl("groups")), [self, id, base](bool ok, int, const QJsonDocument &groups, const QByteArray &) {
            if (!self || !ok || !groups.isObject()) return;   // an array is the bridge's error reply
            QHash<QString, QString> rooms;
            const QJsonObject g = groups.object();
            for (auto it = g.begin(); it != g.end(); ++it) rooms.insert(it.key(), it.value().toObject().value("name").toString());
            net::get(self->m_hue->http(), base.resolved(QUrl("scenes")), [self, id, rooms](bool ok, int, const QJsonDocument &doc, const QByteArray &) {
                if (!self || !ok || !doc.isObject()) return;
                QList<Scene> list;
                const QJsonObject all = doc.object();
                for (auto it = all.begin(); it != all.end(); ++it) {
                    const QJsonObject o = it.value().toObject();
                    if (o.value("recycle").toBool()) continue;   // temporary scenes apps create for themselves
                    const QString group = o.value("group").toString();
                    list << Scene{it.key(), o.value("name").toString(), group,
                                  group.isEmpty() ? QStringLiteral("Light scenes") : rooms.value(group, QStringLiteral("Room %1").arg(group)),
                                  o.value("lights").toVariant().toStringList()};
                }
                std::sort(list.begin(), list.end(), [](const Scene &a, const Scene &b) {
                    return a.room != b.room ? QString::localeAwareCompare(a.room, b.room) < 0 : QString::localeAwareCompare(a.name, b.name) < 0;
                });
                self->m_scenes.insert(id, list);
                self->assign();
            });
        });
    }
}

void HueScenes::assign() {
    QPointer<HueScenes> self(this);
    for (Device *d : m_hue->manager()->devices()) {
        auto *h = qobject_cast<HueDevice *>(d);
        if (!h || h->driver() != m_hue) continue;
        QVariantList list;
        for (const Scene &s : m_scenes.value(h->bridgeId))
            if (s.lights.contains(h->lightId)) list << QVariantMap{{"id", s.id}, {"name", s.name}, {"category", s.room}};
        const QString bridgeId = h->bridgeId;
        h->setScenes(list, [self, bridgeId](const QString &scene) { if (self) self->recall(bridgeId, scene); });
    }
}

// A scene is recalled through its room or zone, which sets every light in it; light scenes
// (no group) go through group 0, which holds all lights.
void HueScenes::recall(const QString &bridgeId, const QString &sceneId) {
    const Bridge b = bridges().value(bridgeId);
    if (b.user.isEmpty()) return;
    QString group = "0";
    for (const Scene &s : m_scenes.value(bridgeId))
        if (s.id == sceneId && !s.group.isEmpty()) group = s.group;
    net::request(m_hue->http(), "PUT", net::hostUrl(b.host).resolved(QUrl(QStringLiteral("/api/%1/groups/%2/action").arg(b.user, group))),
                 QJsonDocument(QJsonObject{{"scene", sceneId}}));
}
