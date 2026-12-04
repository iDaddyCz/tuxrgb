#include "lightjson.h"
#include "core/device.h"
#include "core/devicemanager.h"
#include "core/groups.h"
#include "sync/syncengine.h"
#include <QColor>
#include <QJsonArray>
#include <cmath>

namespace lightjson {

QJsonObject light(Device *d) {
    QJsonArray caps{"power"};
    if (d->canDim()) caps << "brightness";
    if (d->canColor()) caps << "color";
    if (d->canTemp()) caps << "color_temp";
    if (d->canSync()) caps << "screen_sync";
    if (d->canScenes()) caps << "scenes";
    if (d->paintableSegments() > 0) caps << "segment_colors";
    QJsonObject o{{"id", d->id()}, {"name", d->name()}, {"brand", d->brand()}, {"brand_title", d->brandTitle()},
                  {"kind", d->kind()}, {"model", d->model()}, {"model_code", d->modelCode()}, {"address", d->address()},
                  {"online", d->online()}, {"on", d->on()}, {"brightness", d->brightness()},
                  {"color", d->color().name()}, {"color_temp_kelvin", d->colorTemp()},
                  {"capabilities", caps}, {"follows_screen", d->inSync() && d->canSync()}, {"busy", d->busy()}};
    if (d->canTemp()) {
        o["min_kelvin"] = d->minKelvin();
        o["max_kelvin"] = d->maxKelvin();
    }
    if (d->paintableSegments() > 0) o["segment_count"] = d->paintableSegments();
    if (!d->note().isEmpty()) o["note"] = d->note();
    // drivers with more than one way to reach a light say which one is in use (Govee: lan | bluetooth)
    if (const QString t = d->property("transport").toString(); !t.isEmpty()) o["transport"] = t;
    return o;
}

QJsonObject scenes(Device *d) {
    QJsonArray list;
    for (const QVariant &v : d->scenes()) list << QJsonObject::fromVariantMap(v.toMap());
    return {{"id", d->id()}, {"name", d->name()}, {"scenes", list}};
}

QJsonObject sync(SyncEngine *s, DeviceManager *mgr) {
    QJsonArray following;
    for (Device *d : mgr->devices())
        if (s->takesPart(d)) following << d->id();
    QJsonObject o{{"state", s->state()}, {"active", s->active()}, {"lights", following},
                  {"capture_fps", s->captureFps()}, {"skipped_frames", qint64(s->skippedFrames())},
                  {"profile", s->profiles()->active()},
                  {"settings", QJsonObject{{"brightness", s->brightness()}, {"saturation", s->saturation()},
                                           {"smoothing", s->smoothing()}, {"depth", s->depth()}, {"gamma", s->gamma()},
                                           {"fps", s->fps()},
                                           {"source", s->source()}, {"music_mode", s->musicMode()}, {"sensitivity", s->sensitivity()}}}};
    if (!s->error().isEmpty()) o["error"] = s->error();
    if (s->listening()) {
        const MusicLevels m = s->musicLevels();
        auto r = [](float v) { return std::round(v * 1000.0) / 1000.0; };
        o["music"] = QJsonObject{{"silent", m.silent}, {"level", r(m.level)}, {"bass", r(m.bass)}, {"mid", r(m.mid)},
                                 {"treble", r(m.treble)}, {"beats", qint64(m.beats)}};
    }
    if (s->sourceSize().isValid()) o["source"] = QJsonObject{{"width", s->sourceSize().width()}, {"height", s->sourceSize().height()}};
    return o;
}

QJsonObject group(LightGroup *g) {
    QJsonArray caps{"power"}, names;
    if (g->canDim()) caps << "brightness";
    if (g->canColor()) caps << "color";
    if (g->canTemp()) caps << "color_temp";
    for (Device *d : g->lights()) names << d->name();
    QJsonObject o{{"id", g->id()}, {"name", g->name()}, {"members", QJsonArray::fromStringList(g->members())},
                  {"member_names", names}, {"online", g->online()}, {"on", g->on()}, {"brightness", g->brightness()},
                  {"color", g->color().name()}, {"color_temp_kelvin", g->colorTemp()}, {"capabilities", caps}, {"busy", g->busy()}};
    if (g->canTemp()) {
        o["min_kelvin"] = g->minKelvin();
        o["max_kelvin"] = g->maxKelvin();
    }
    return o;
}

static QColor parseColor(const QJsonValue &v) {
    const QString s = v.toString().trimmed();
    QColor c(s);
    if (!c.isValid() && !s.startsWith('#')) c = QColor('#' + s);
    return c;
}

QString validateChange(const QJsonObject &ch) {
    static const QStringList known{"on", "brightness", "color", "color_temp_kelvin", "scene", "segments"};
    for (auto it = ch.begin(); it != ch.end(); ++it)
        if (!known.contains(it.key()) && it.key() != "light") return QStringLiteral("Unknown field \"%1\"").arg(it.key());
    if (ch.contains("on") && !ch.value("on").isBool()) return "\"on\" must be true or false";
    if (ch.contains("brightness")) {
        const QJsonValue b = ch.value("brightness");
        if (!b.isDouble() || b.toDouble() < 0 || b.toDouble() > 100) return "\"brightness\" must be a number from 0 to 100";
    }
    if (ch.contains("color") && !parseColor(ch.value("color")).isValid())
        return "\"color\" must be #RRGGBB or a colour name such as \"orange\"";
    if (ch.contains("color_temp_kelvin") && !ch.value("color_temp_kelvin").isDouble()) return "\"color_temp_kelvin\" must be a number";
    if (ch.contains("color") && ch.contains("color_temp_kelvin")) return "Give either \"color\" or \"color_temp_kelvin\", not both";
    if (ch.contains("scene")) {
        if (!ch.value("scene").isString() || ch.value("scene").toString().trimmed().isEmpty())
            return "\"scene\" must be a scene id or name from the light's scene list";
        if (ch.contains("color") || ch.contains("color_temp_kelvin") || ch.contains("segments"))
            return "A scene sets the colours itself; give \"scene\" without \"color\", \"color_temp_kelvin\" or \"segments\"";
        if (ch.contains("on") && !ch.value("on").toBool()) return "A scene switches the light on; leave out \"on\": false";
    }
    if (ch.contains("segments")) {
        const QJsonArray segs = ch.value("segments").toArray();
        if (!ch.value("segments").isArray() || segs.isEmpty()) return "\"segments\" must be a list of colours, first segment first";
        for (const QJsonValue &v : segs)
            if (!parseColor(v).isValid()) return "Every entry of \"segments\" must be #RRGGBB or a colour name";
        if (ch.contains("color") || ch.contains("color_temp_kelvin")) return "Give either \"segments\" or one colour, not both";
    }
    return {};
}

QString applyChange(Device *d, const QJsonObject &ch) {
    if (const QString e = validateChange(ch); !e.isEmpty()) return e;
    if (!d->online()) return QStringLiteral("%1 is offline").arg(d->name());
    if (d->busy()) return QStringLiteral("%1 is following the screen; stop screen sync first").arg(d->name());
    if (ch.contains("brightness") && !d->canDim()) return QStringLiteral("%1 can't be dimmed").arg(d->name());
    if (ch.contains("color") && !d->canColor()) return QStringLiteral("%1 has no colour").arg(d->name());
    if (ch.contains("color_temp_kelvin") && !d->canTemp()) return QStringLiteral("%1 has no white temperature setting").arg(d->name());
    if (ch.contains("segments") && d->paintableSegments() == 0) return QStringLiteral("%1 can't colour its segments one by one").arg(d->name());
    QString scene;
    if (ch.contains("scene")) {
        if (!d->canScenes()) return QStringLiteral("%1 has no scenes").arg(d->name());
        scene = d->findScene(ch.value("scene").toString());
        if (scene.isEmpty()) return QStringLiteral("%1 has no scene \"%2\"; list its scenes first").arg(d->name(), ch.value("scene").toString());
    }

    const bool off = (ch.contains("on") && !ch.value("on").toBool())
                  || (ch.contains("brightness") && ch.value("brightness").toDouble() < 0.5);
    if (off) { d->setOn(false); return {}; }
    if (!scene.isEmpty()) d->applyScene(scene);   // before brightness, so a given brightness wins
    if (ch.contains("segments")) {
        QList<QColor> colors;
        for (const QJsonValue &v : ch.value("segments").toArray()) colors << parseColor(v);
        d->setSegmentColors(colors.mid(0, d->paintableSegments()));
    }
    if (ch.contains("brightness")) d->setBrightness(qBound(1, qRound(ch.value("brightness").toDouble()), 100));
    if (ch.contains("color")) d->setColor(parseColor(ch.value("color")));
    if (ch.contains("color_temp_kelvin"))
        d->setColorTemp(qBound(d->minKelvin(), ch.value("color_temp_kelvin").toInt(), d->maxKelvin()));
    // setting brightness, colour or temperature means the light should be on
    if (ch.value("on").toBool()) d->setOn(true);
    else if (!d->on() && (ch.contains("brightness") || ch.contains("color") || ch.contains("color_temp_kelvin") || ch.contains("segments"))) d->setOn(true);
    return {};
}

// Light changes for a group: members that can't take part of the change (no colour, offline,
// busy with screen sync) are listed as skipped instead of failing the whole group.
QJsonObject applyGroupChange(LightGroup *g, const QJsonObject &change) {
    QJsonArray done, problems;
    for (Device *d : g->lights()) {
        QJsonObject own = change;
        if (!d->canDim() && own.contains("brightness") && own.value("brightness").toDouble() >= 0.5) {
            own.remove("brightness");   // a plug in a group still follows "on at 40 %"
            own["on"] = true;
        }
        if (!d->canColor()) own.remove("color");
        if (!d->canTemp()) own.remove("color_temp_kelvin");
        const QString e = own.isEmpty() ? QStringLiteral("%1 can't do that").arg(d->name()) : applyChange(d, own);
        if (e.isEmpty()) done << light(d);
        else problems << QJsonObject{{"id", d->id()}, {"error", e}};
    }
    const QList<Device *> found = g->lights();
    for (const QString &id : g->members())
        if (std::none_of(found.begin(), found.end(), [&](Device *d) { return d->id() == id; }))
            problems << QJsonObject{{"id", id}, {"error", "not found on the network right now"}};
    QJsonObject out{{"lights", done}};
    if (!problems.isEmpty()) out["skipped"] = problems;
    return out;
}

QString applySyncSettings(SyncEngine *s, const QJsonObject &set) {
    static const QStringList known{"brightness", "saturation", "smoothing", "depth", "gamma", "fps", "sensitivity"};
    static const QHash<QString, QStringList> choices{{"source", {"screen", "music", "both"}},
                                                     {"music_mode", {"spectrum", "pulse", "glow"}}};
    for (auto it = set.begin(); it != set.end(); ++it) {
        if (choices.contains(it.key())) {
            if (!choices[it.key()].contains(it.value().toString()))
                return QStringLiteral("\"%1\" must be one of: %2").arg(it.key(), choices[it.key()].join(", "));
            continue;
        }
        if (!known.contains(it.key())) return QStringLiteral("Unknown setting \"%1\"").arg(it.key());
        if (!it.value().isDouble()) return QStringLiteral("\"%1\" must be a number").arg(it.key());
    }
    // one change and one save; the active profile takes over the settings it keeps
    if (!set.isEmpty()) s->applySettings(set);
    // music settings are not part of a profile
    if (set.contains("sensitivity")) s->setSensitivity(set.value("sensitivity").toDouble());
    if (set.contains("music_mode")) s->setMusicMode(set.value("music_mode").toString());
    if (set.contains("source")) s->setSource(set.value("source").toString());
    return {};
}
}
