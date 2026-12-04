#include "device.h"
#include "driver.h"
#include "devicemanager.h"
#include <QJsonArray>
#include <QRegularExpression>
#include <QThread>

Device::Device(Driver *driver, const QString &uid)
    : QObject(driver->manager()), m_driver(driver), m_brand(driver->brand()), m_uid(uid) {
    m_queueTimer.setSingleShot(true);
    connect(&m_queueTimer, &QTimer::timeout, this, &Device::pump);
}

QString Device::brandTitle() const { return m_driver->title(); }

QString Device::name() const {
    if (!m_userName.isEmpty()) return m_userName;
    if (!m_externalName.isEmpty()) return m_externalName;
    if (!m_model.isEmpty()) return m_model;
    return brandTitle() + " light";
}

int Device::segmentCount() const {
    int n = 0;
    for (const Bar &b : m_bars) n += b.count;
    return n;
}

QVariantList Device::barsVariant() const {
    QVariantList l;
    for (const Bar &b : m_bars)
        l << QVariantMap{{"edge", b.edge}, {"reversed", b.reversed}, {"count", b.count},
                         {"start", b.start}, {"end", b.end}, {"depth", b.depth}};
    return l;
}

void Device::enqueue(const QString &key, std::function<void()> fn, int gapMs, bool coalesce) {
    const int gap = gapMs >= 0 ? gapMs : commandGap(key);
    // a slider drag produces many values: only the newest pending one of a kind is kept
    if (coalesce && !m_queue.isEmpty() && m_queue.last().key == key)
        m_queue.last() = {key, std::move(fn), gap};
    else
        m_queue.append({key, std::move(fn), gap});
    if (!m_queueTimer.isActive()) pump();
}

void Device::pump() {
    if (m_queue.isEmpty()) {
        if (!m_busy) refresh();   // read back what the light actually did
        return;
    }
    const Cmd c = m_queue.takeFirst();
    c.fn();
    m_queueTimer.start(m_queue.isEmpty() ? qMax(c.gap, 600) : c.gap);
}

void Device::flushQueue() {
    if (m_queueTimer.isActive()) {
        QThread::msleep(qMin(m_queueTimer.remainingTime() + 10, 700));
        m_queueTimer.stop();
    }
    while (!m_queue.isEmpty()) {
        const Cmd c = m_queue.takeFirst();
        c.fn();
        QThread::msleep(c.gap);
    }
}

void Device::setExternalName(const QString &n, const QString &source) {
    const QString t = n.trimmed();
    if (t == m_externalName && source == m_externalSource) return;
    m_externalName = t;
    m_externalSource = t.isEmpty() ? QString() : source;
    emit changed();
    emit configChanged();
}

QString Device::macAddress() const {
    // Shelly "2cbcbbc09690-rgbw0", WLED and WiZ "2cbcbbc09690"
    QString hex = m_uid.section('-', 0, 0).toLower();
    hex.remove(':');
    static const QRegularExpression twelveHex("^[0-9a-f]{12}$");
    return twelveHex.match(hex).hasMatch() ? hex : QString();
}

void Device::setName(const QString &n) {
    const QString t = n.trimmed();
    if (t == m_userName || (m_userName.isEmpty() && t == name())) return;
    m_userName = t;
    emit changed();
    emit configChanged();
}

void Device::setOn(bool v) {
    m_on = v;
    hold();
    emit changed();
    enqueue("power", [this, v] { sendPower(v); });
}

void Device::setBrightness(int v) {
    if (!(m_caps & Dim)) return;
    v = qBound(1, v, 100);
    m_brightness = v;
    hold();
    emit changed();
    enqueue("brightness", [this, v] { sendBrightness(v); });
}

void Device::setColor(const QColor &c) {
    if (!(m_caps & Color) || !c.isValid()) return;
    m_color = c;
    m_colorTemp = 0;
    hold();
    emit changed();
    enqueue("color", [this, c] { sendColor(c); });
}

void Device::setColorTemp(int kelvin) {
    if (!(m_caps & Temp)) return;
    kelvin = qBound(m_minKelvin, kelvin, m_maxKelvin);
    m_colorTemp = kelvin;
    hold();
    emit changed();
    enqueue("color", [this, kelvin] { sendColorTemp(kelvin); });
}

void Device::setScenes(const QVariantList &scenes, std::function<void(const QString &)> apply) {
    m_sceneApply = std::move(apply);
    if (scenes == m_scenes) return;
    const bool had = !m_scenes.isEmpty();
    m_scenes = scenes;
    emit scenesChanged();
    if (had != !m_scenes.isEmpty()) emit changed();   // the capability list changed
}

QString Device::findScene(const QString &idOrName) const {
    const QString want = idOrName.trimmed();
    if (want.isEmpty()) return {};
    const QVariantList list = scenes();
    for (const QVariant &v : list)
        if (v.toMap().value("id").toString() == want) return want;
    // people and agents name scenes; ids are opaque
    for (const QVariant &v : list)
        if (v.toMap().value("name").toString().compare(want, Qt::CaseInsensitive) == 0) return v.toMap().value("id").toString();
    return {};
}

void Device::noteSceneStarted() {
    m_on = true;
    hold();
    emit changed();
}

void Device::applyScene(const QString &id) {
    if (!m_sceneApply || findScene(id) != id) return;
    noteSceneStarted();
    enqueue("scene", [fn = m_sceneApply, id] { fn(id); });
}

void Device::setInSync(bool v) {
    if (v == m_inSync) return;
    m_inSync = v;
    emit layoutChanged();
    emit configChanged();
}

void Device::setBar(int index, const QString &edge, bool reversed) {
    if (index < 0 || index >= m_bars.size()) return;
    Bar &b = m_bars[index];
    if (b.edge == edge && b.reversed == reversed) return;
    b.edge = edge;
    b.reversed = reversed;
    m_hasLayout = true;
    emit layoutChanged();
    emit configChanged();
}

void Device::setBarCount(int index, int count) {
    if (!(m_caps & EditBars) || index < 0 || index >= m_bars.size()) return;
    count = qBound(1, count, 1000);
    if (m_bars[index].count == count) return;
    m_bars[index].count = count;
    m_hasLayout = true;
    emit layoutChanged();
    emit configChanged();
}

void Device::addBar() {
    if (!(m_caps & EditBars) || m_bars.size() >= 8) return;
    m_bars << Bar{"top", false, 10};
    m_hasLayout = true;
    emit layoutChanged();
    emit configChanged();
}

void Device::removeBar(int index) {
    if (!(m_caps & EditBars) || m_bars.size() <= 1 || index < 0 || index >= m_bars.size()) return;
    m_bars.removeAt(index);
    emit layoutChanged();
    emit configChanged();
}

void Device::setBarZone(int index, const QString &edge, qreal start, qreal end, bool reversed) {
    static const QStringList edges{"left", "right", "top", "bottom", "all"};
    if (index < 0 || index >= m_bars.size() || !edges.contains(edge)) return;
    start = qBound(0.0, start, 0.98);
    end = qBound(start + 0.02, end, 1.0);
    QList<Bar> bars = m_bars;
    Bar &b = bars[index];
    b.edge = edge;
    b.start = start;
    b.end = end;
    b.reversed = reversed;
    setBars(bars);
}

void Device::setBarDepth(int index, qreal depth) {
    if (index < 0 || index >= m_bars.size()) return;
    QList<Bar> bars = m_bars;
    bars[index].depth = depth < 0.02 ? 0.0 : qMin(depth, 0.5);
    setBars(bars);
}

void Device::setBars(const QList<Bar> &bars) {
    if (bars.isEmpty() || bars == m_bars) return;
    // lights with a fixed segment layout keep their parts; only placement can change
    if (!(m_caps & EditBars)) {
        if (bars.size() != m_bars.size()) return;
        for (int i = 0; i < bars.size(); ++i)
            if (bars[i].count != m_bars[i].count) return;
    }
    m_bars = bars;
    m_hasLayout = true;
    emit layoutChanged();
    emit configChanged();
}

void Device::setBusy(bool v) {
    if (v == m_busy) return;
    m_busy = v;
    emit changed();
}

QColor Device::average(const QList<QColor> &colors) {
    if (colors.isEmpty()) return Qt::black;
    int r = 0, g = 0, b = 0;
    for (const QColor &c : colors) { r += c.red(); g += c.green(); b += c.blue(); }
    const int n = int(colors.size());
    return QColor(r / n, g / n, b / n);
}

void Device::streamBegin(int brightness) {
    m_streamBrightness = brightness;
    enqueue("power", [this] { sendPower(true); });
    if (m_caps & Dim) enqueue("brightness", [this, brightness] { sendBrightness(brightness); });
}

// single-colour lights show the average of their zone
void Device::streamFrame(const QList<QColor> &colors) { sendColor(average(colors)); }

void Device::streamEnd(const Snapshot &restoreTo) { restore(restoreTo); }

void Device::restore(const Snapshot &s) {
    if (!s.known) return;
    if (s.on) {
        if (m_caps & Dim) enqueue("brightness", [this, b = s.brightness] { sendBrightness(b); });
        if (s.colorTemp > 0 && (m_caps & Temp)) enqueue("color", [this, k = s.colorTemp] { sendColorTemp(k); });
        else if (m_caps & Color) enqueue("color", [this, c = s.color] { sendColor(c); });
        enqueue("power", [this] { sendPower(true); }, -1, false);
    } else {
        enqueue("power", [this] { sendPower(false); }, -1, false);
        enqueue("power", [this] { sendPower(false); }, -1, false);
    }
}

void Device::poll() {
    // A light being streamed to is left alone: a status query in the middle of a stream made
    // Govee bars black out for a moment every time. The stream itself is the proof of life.
    if (m_busy) { missedPolls = 0; return; }
    if (++missedPolls > 3) reportOnline(false);
    refresh();
}

void Device::reportOnline(bool v) {
    if (v) missedPolls = 0;
    if (v == m_online) return;
    m_online = v;
    emit changed();
}

void Device::reportState(bool on, int brightness, const QColor &color, int colorTemp) {
    reportOnline(true);
    if (m_hold.isValid() && m_hold.elapsed() < 1500) return;
    m_statusAt.restart();
    brightness = qBound(0, brightness, 100);
    // an invalid colour means "this light has none" (switches) or "not reported"
    if (on == m_on && brightness == m_brightness && (!color.isValid() || color == m_color) && colorTemp == m_colorTemp) return;
    m_on = on;
    m_brightness = brightness;
    if (color.isValid()) m_color = color;
    m_colorTemp = colorTemp;
    emit changed();
}

void Device::setAddress(const QString &a) {
    if (a == m_address) return;
    m_address = a;
    emit changed();
    emit configChanged();
}

void Device::setModel(const QString &model, const QString &code) {
    if (model == m_model && code == m_modelCode) return;
    m_model = model;
    m_modelCode = code;
    emit changed();
    emit configChanged();
}

void Device::setKind(const QString &k) { if (k != m_kind) { m_kind = k; emit changed(); } }
void Device::setCaps(int caps) {
    if (caps == m_caps) return;
    m_caps = caps;
    ensureSyncZone();
    emit changed();
}

// A light that can follow the screen needs at least one zone to sample, or screen sync skips
// it without a word. Drivers that know the light's layout replace this whole-screen default.
void Device::ensureSyncZone() {
    if (!(m_caps & Sync) || !m_bars.isEmpty()) return;
    m_bars = {Bar{"all", false, 1}};
    emit layoutChanged();
}
void Device::setNote(const QString &n) { if (n != m_note) { m_note = n; emit changed(); } }

void Device::setKelvinRange(int min, int max) {
    if (min <= 0 || max <= min || (min == m_minKelvin && max == m_maxKelvin)) return;
    m_minKelvin = min;
    m_maxKelvin = max;
    emit changed();
}

void Device::setLedCount(int n) {
    if (n == m_ledCount) return;
    m_ledCount = n;
    if (!m_hasLayout || segmentCount() == 0) {
        m_bars = {Bar{"top", false, qMax(1, n)}};
        emit layoutChanged();
    }
    emit changed();
}

void Device::setDefaultBars(const QList<Bar> &bars) {
    if (m_hasLayout && !m_bars.isEmpty()) return;
    m_bars = bars;
    m_hasLayout = true;
    emit layoutChanged();
}

QJsonObject Device::toJson() const {
    QJsonArray bars;
    for (const Bar &b : m_bars) {
        QJsonObject o{{"edge", b.edge}, {"reversed", b.reversed}, {"count", b.count}};
        // only parts moved in the zone editor carry a zone, so older versions read the rest as before
        if (b.start > 0.0 || b.end < 1.0) { o["start"] = b.start; o["end"] = b.end; }
        if (b.depth > 0.0) o["depth"] = b.depth;
        bars << o;
    }
    QJsonObject o{{"name", m_userName}, {"externalName", m_externalName}, {"externalSource", m_externalSource}, {"model", m_model}, {"modelCode", m_modelCode}, {"address", m_address},
                  {"inSync", m_inSync}, {"bars", bars}, {"caps", m_caps}, {"kind", m_kind}};
    saveExtra(o);
    return o;
}

void Device::fromJson(const QJsonObject &o) {
    m_userName = o.value("name").toString();
    m_externalName = o.value("externalName").toString();
    m_externalSource = o.value("externalSource").toString();
    m_model = o.value("model").toString();
    m_modelCode = o.value("modelCode").toString(o.value("sku").toString());
    m_address = o.value("address").toString(o.value("ip").toString());
    m_inSync = o.value("inSync").toBool(false);
    m_kind = o.value("kind").toString("light");
    if (o.contains("caps")) m_caps = o.value("caps").toInt(Power);
    m_bars.clear();
    for (const QJsonValue &v : o.value("bars").toArray()) {
        const QJsonObject b = v.toObject();
        Bar bar{b.value("edge").toString("all"), b.value("reversed").toBool(), qMax(1, b.value("count").toInt(1))};
        bar.start = qBound(0.0, b.value("start").toDouble(0.0), 0.98);
        bar.end = qBound(bar.start + 0.02, b.value("end").toDouble(1.0), 1.0);
        bar.depth = qBound(0.0, b.value("depth").toDouble(0.0), 0.5);
        m_bars << bar;
    }
    m_hasLayout = !m_bars.isEmpty();
    ensureSyncZone();
    loadExtra(o);
}
