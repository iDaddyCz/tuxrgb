#include "syncengine.h"
#include "core/config.h"
#include "core/device.h"
#include "core/devicemanager.h"
#include <QDebug>
#include <QEventLoop>
#include <QJsonObject>
#include <QPointer>
#include <QThread>
#include <cmath>

static constexpr qint64 kFresh = 650;   // a status younger than this counts as just read

SyncEngine::SyncEngine(Config *config, DeviceManager *devices, QObject *parent)
    : QObject(parent), m_config(config), m_devices(devices) {
    const QJsonObject s = config->section("sync");
    m_brightness = qBound(1, s.value("brightness").toInt(100), 100);
    m_saturation = qBound(0.5, s.value("saturation").toDouble(1.4), 2.5);
    m_smoothing = qBound(0.0, s.value("smoothing").toDouble(0.6), 0.95);
    m_depth = qBound(0.02, s.value("depth").toDouble(0.12), 0.5);
    m_gamma = qBound(0.5, s.value("gamma").toDouble(1.2), 2.5);
    m_fps = qBound(5, s.value("fps").toInt(30), 60);
    m_clock.start();

    m_timer.setTimerType(Qt::PreciseTimer);
    connect(&m_timer, &QTimer::timeout, this, &SyncEngine::tick);
    connect(&m_statsTimer, &QTimer::timeout, this, [this] {
        const int fps = int(m_serial - m_serialAtStats);
        m_serialAtStats = m_serial;
        const QSize src = m_capture.sourceSize();
        if (fps != m_captureFps || src != m_source) {
            m_captureFps = fps;
            m_source = src;
            emit statsChanged();
        }
    });

    connect(&m_capture, &PortalCapture::started, this, [this](const QString &token) {
        m_config->setValue("restoreToken", token);
        beginSync(0);
    });
    connect(&m_capture, &PortalCapture::failed, this, [this](const QString &message) {
        const auto syncing = m_syncing;
        m_syncing.clear();
        for (Device *d : syncing)
            if (!m_identify.contains(d)) release(d);
        m_statsTimer.stop();
        setState("error", message);
        updateTimer();
    });

    auto watch = [this](Device *d) {
        connect(d, &Device::layoutChanged, this, [this] { rebuildStrips(); emit previewChanged(); });
    };
    for (Device *d : devices->devices()) watch(d);
    connect(devices, &DeviceManager::deviceAdded, this, [this, watch](Device *d) {
        watch(d);
        rebuildStrips();
        emit previewChanged();
    });
    connect(devices, &DeviceManager::deviceRemoved, this, [this](Device *d) {
        m_syncing.removeAll(d);
        m_identify.remove(d);
        m_taken.remove(d);
        m_restoring.remove(d);
        m_smooth.remove(d);
        m_lastSent.remove(d);
        rebuildStrips();
        emit previewChanged();
        emit stateChanged();
    });
    rebuildStrips();
    m_profiles = new SyncProfiles(config, devices, this);
}

void SyncEngine::setState(const QString &s, const QString &error) {
    m_state = s;
    m_error = error;
    emit stateChanged();
}

void SyncEngine::saveSettings() {
    m_config->setSection("sync", {{"brightness", m_brightness}, {"saturation", m_saturation},
        {"smoothing", m_smoothing}, {"depth", m_depth}, {"gamma", m_gamma}, {"fps", m_fps}});
    emit settingsChanged();
}

void SyncEngine::setBrightness(int v) {
    v = qBound(1, v, 100);
    if (v == m_brightness) return;
    m_brightness = v;
    for (Device *d : m_syncing) d->streamBegin(v);   // re-applies brightness the light's own way
    saveSettings();
}
void SyncEngine::setSaturation(qreal v) { m_saturation = qBound(0.5, v, 2.5); saveSettings(); }
void SyncEngine::setSmoothing(qreal v) { m_smoothing = qBound(0.0, v, 0.95); saveSettings(); }
void SyncEngine::setDepth(qreal v) { m_depth = qBound(0.02, v, 0.5); saveSettings(); }
void SyncEngine::setGamma(qreal v) { m_gamma = qBound(0.5, v, 2.5); saveSettings(); }

void SyncEngine::setPreviewEnabled(bool v) {
    if (v == m_preview) return;
    m_preview = v;
    emit settingsChanged();
}

void SyncEngine::applySettings(const QJsonObject &s) {
    if (s.contains("brightness")) {
        const int b = qBound(1, s.value("brightness").toInt(), 100);
        if (b != m_brightness)
            for (Device *d : m_syncing) d->streamBegin(b);
        m_brightness = b;
    }
    if (s.contains("saturation")) m_saturation = qBound(0.5, s.value("saturation").toDouble(), 2.5);
    if (s.contains("smoothing")) m_smoothing = qBound(0.0, s.value("smoothing").toDouble(), 0.95);
    if (s.contains("depth")) m_depth = qBound(0.02, s.value("depth").toDouble(), 0.5);
    if (s.contains("gamma")) m_gamma = qBound(0.5, s.value("gamma").toDouble(), 2.5);
    if (s.contains("fps")) {
        // a running capture keeps the frame-rate cap it was opened with until the next start;
        // restarting it here would flash every light back to its own state
        m_fps = qBound(5, s.value("fps").toInt(), 60);
        if (m_timer.isActive()) m_timer.setInterval(1000 / m_fps);
    }
    saveSettings();
}

bool SyncEngine::takesPart(Device *d) const {
    return d->inSync() && d->canSync() && (m_only.isEmpty() || m_only.contains(d->id()));
}

// Lights that leave are put back; lights that join are taken over without stopping the others.
void SyncEngine::setLightFilter(const QStringList &ids) {
    if (ids == m_only) return;
    m_only = ids;
    if (active()) {
        QList<Device *> wanted;
        for (Device *d : m_devices->devices())
            if (takesPart(d) && d->segmentCount() > 0) wanted << d;
        if (wanted.isEmpty()) {
            stop();
            setState("error", tr("No lights in this profile are set to follow the screen"));
            return;
        }
        for (Device *d : QList<Device *>(m_syncing))
            if (!wanted.contains(d)) {
                m_syncing.removeAll(d);
                if (!m_identify.contains(d)) release(d);
            }
        for (Device *d : wanted) {
            if (m_syncing.contains(d)) continue;
            m_syncing << d;
            if (m_state != "running") continue;   // beginSync takes it over
            const qint64 age = d->statusAge();
            if (age >= 0 && age <= 1500) { takeOver(d, m_brightness); continue; }
            d->refresh();   // the state to put back later must be fresh
            QPointer<Device> p(d);
            QTimer::singleShot(400, this, [this, p] {
                if (p && m_state == "running" && m_syncing.contains(p) && !m_taken.contains(p)) takeOver(p, m_brightness);
            });
        }
        emit stateChanged();
    }
    rebuildStrips();
    emit previewChanged();
}

void SyncEngine::start() {
    if (active()) return;
    m_syncing.clear();
    for (Device *d : m_devices->devices())
        if (takesPart(d) && d->segmentCount() > 0) m_syncing << d;
    if (m_syncing.isEmpty()) {
        setState("error", m_only.isEmpty() ? tr("No lights are set to follow the screen")
                                           : tr("No lights in this profile are set to follow the screen"));
        return;
    }
    setState("starting");
    m_capture.start(m_config->value("restoreToken").toString(), m_fps);
}

// The state to restore later is read from the light itself, so it must be fresh: right after
// launch (or after a change made elsewhere) the cached values can be wrong.
void SyncEngine::beginSync(int attempt) {
    if (m_state != "starting") return;
    bool stale = false;
    for (Device *d : m_syncing) {
        if (m_taken.contains(d)) continue;
        const qint64 age = d->statusAge();
        if (age < 0 || age > 1500) {
            stale = true;
            d->refresh();
        }
    }
    if (stale && attempt < 8) {
        QTimer::singleShot(250, this, [this, attempt] { beginSync(attempt + 1); });
        return;
    }
    for (Device *d : m_syncing) takeOver(d, m_brightness);
    m_serialAtStats = m_serial;
    m_statsTimer.start(1000);
    setState("running");
    updateTimer();
}

void SyncEngine::stop() {
    if (!active()) {
        if (m_state == "error") setState("off");
        return;
    }
    m_capture.stop();
    m_statsTimer.stop();
    const auto syncing = m_syncing;
    m_syncing.clear();
    for (Device *d : syncing)
        if (!m_identify.contains(d)) release(d);
    m_frame = QImage();
    m_captureFps = 0;
    emit statsChanged();
    setState("off");
    rebuildStrips();
    emit previewChanged();
    updateTimer();
}

void SyncEngine::toggle() { active() ? stop() : start(); }

void SyncEngine::forgetScreen() { m_config->setValue("restoreToken", QString()); }

void SyncEngine::shutdown() {
    m_capture.stop();
    m_timer.stop();
    m_syncing.clear();
    m_identify.clear();
    QList<QPair<Device *, Taken>> restored;
    for (auto it = m_taken.cbegin(); it != m_taken.cend(); ++it)
        if (it.value().known && it.key()->canVerifyRestore()) restored.append({it.key(), it.value()});
    const auto taken = m_taken.keys();
    for (Device *d : taken) release(d, true);
    // let network requests leave, then check and repeat like verifyRestore does
    for (int attempt = 0; attempt < 4; ++attempt) {
        for (const auto &r : restored) r.first->refresh();
        QEventLoop loop;
        QTimer::singleShot(500, &loop, &QEventLoop::quit);
        loop.exec();
        QList<QPair<Device *, Taken>> wrong;
        for (const auto &r : restored)
            if (!matches(r.first, r.second)) wrong.append(r);
        if (wrong.isEmpty()) break;
        for (const auto &r : wrong) { r.first->restore(r.second); r.first->flushQueue(); }
        restored = wrong;
    }
}

void SyncEngine::takeOver(Device *d, int brightness) {
    if (!m_taken.contains(d)) {
        // if the light is still being put back from an earlier run, that earlier state is the real one
        const bool pending = m_restoring.contains(d);
        m_taken.insert(d, pending ? m_restoring.take(d) : d->snapshot());
        const Taken &t = m_taken[d];
        qInfo().noquote() << QStringLiteral("%1: taking over (was %2, %3 %)").arg(d->name(),
            !t.known ? "unknown" : t.on ? "on" : "off").arg(t.brightness);
    }
    d->setBusy(true);
    d->streamBegin(brightness);
    m_smooth.remove(d);
    m_lastSent.remove(d);
}

void SyncEngine::release(Device *d, bool blocking) {
    if (!m_taken.contains(d)) return;
    const Taken t = m_taken.take(d);
    qInfo().noquote() << QStringLiteral("%1: restoring (%2, %3 %)").arg(d->name(),
        !t.known ? "unknown, leaving as is" : t.on ? "on" : "off").arg(t.brightness);
    d->streamEnd(t);
    if (t.known && !blocking && d->canVerifyRestore()) {
        m_restoring.insert(d, t);
        QTimer::singleShot(2200, this, [this, d, t] { if (m_restoring.contains(d)) verifyRestore(d, t, 0); });
    }
    if (blocking) d->flushQueue();
    m_smooth.remove(d);
    m_lastSent.remove(d);
    d->setBusy(false);
}

bool SyncEngine::matches(Device *d, const Taken &want) {
    const qint64 age = d->statusAge();
    return age >= 0 && age < kFresh && d->on() == want.on && (!d->canDim() || !want.on || d->brightness() == want.brightness);
}

// A light can ignore a command while it is still fading in or leaving sync mode, so the
// restore is checked against what the light reports and repeated until it matches.
void SyncEngine::verifyRestore(Device *d, Taken want, int attempt) {
    if (m_taken.contains(d)) return;
    d->refresh();
    QTimer::singleShot(500, this, [this, d, want, attempt] {
        if (m_taken.contains(d) || !m_restoring.contains(d)) return;
        if (matches(d, want)) { m_restoring.remove(d); return; }
        if (attempt >= 4) {
            m_restoring.remove(d);
            qWarning().noquote() << QStringLiteral("%1: could not confirm its earlier state").arg(d->name());
            return;
        }
        qInfo().noquote() << QStringLiteral("%1: not back to %2, %3 % yet (reports %4, %5 %, %6 ms ago), sending again")
                                 .arg(d->name(), want.on ? "on" : "off").arg(want.brightness)
                                 .arg(d->on() ? "on" : "off").arg(d->brightness()).arg(d->statusAge());
        d->restore(want);
        QTimer::singleShot(1600, this, [this, d, want, attempt] { if (m_restoring.contains(d)) verifyRestore(d, want, attempt + 1); });
    });
}

void SyncEngine::identify(QObject *device) {
    auto *d = qobject_cast<Device *>(device);
    if (!d || !m_devices->devices().contains(d)) return;
    if (!m_taken.contains(d)) {
        if (d->statusAge() < 0 || d->statusAge() > 6000) {   // need the real state first
            d->refresh();
            QPointer<Device> p(d);
            QTimer::singleShot(400, this, [this, p] { if (p && p->statusAge() >= 0) identify(p); });
            return;
        }
    }
    if (!d->canSync()) {   // on/off-only lights blink instead
        if (!m_taken.contains(d)) m_taken.insert(d, d->snapshot());
        d->setBusy(true);
        blink(d, 0);
        return;
    }
    if (!m_taken.contains(d)) takeOver(d, 80);
    m_identify[d] = m_clock.elapsed() + 8000;
    updateTimer();
}

void SyncEngine::blink(Device *d, int step) {
    if (!m_taken.contains(d) || m_syncing.contains(d)) return;
    if (step >= 6) {
        const Taken t = m_taken.take(d);
        d->restore(t);
        d->setBusy(false);
        return;
    }
    d->setOn(step % 2 == (m_taken[d].on ? 0 : 1) ? false : true);
    QTimer::singleShot(900, this, [this, d, step] { blink(d, step + 1); });
}

void SyncEngine::updateTimer() {
    const bool need = m_state == "running" || !m_identify.isEmpty();
    if (need && !m_timer.isActive()) m_timer.start(1000 / m_fps);
    else if (!need) m_timer.stop();
}

// Left bars red, right green, top blue, bottom amber, whole-screen purple; the end nearest
// the top (or left) is white.
QList<QColor> SyncEngine::identifyPattern(Device *d) const {
    QList<QColor> out;
    for (const Bar &b : d->bars()) {
        const QColor base = b.edge == "left" ? QColor(120, 0, 0) : b.edge == "right" ? QColor(0, 110, 0)
                          : b.edge == "top" ? QColor(0, 0, 130) : b.edge == "bottom" ? QColor(120, 70, 0) : QColor(90, 0, 120);
        for (int i = 0; i < b.count; ++i) {
            const qreal p = (i + 0.5) / b.count;
            const qreal pos = b.reversed ? 1.0 - p : p;
            out << (b.count > 1 && pos < 0.3 ? QColor(255, 255, 255) : base);
        }
    }
    return out;
}

QList<QColor> SyncEngine::sample(Device *d, const QImage &img) {
    const int w = img.width(), h = img.height();
    QList<QVector3D> target;
    for (const Bar &b : d->bars()) {
        const bool vertical = b.edge == "left" || b.edge == "right";
        for (int i = 0; i < b.count; ++i) {
            qreal p0 = qreal(i) / b.count, p1 = qreal(i + 1) / b.count;
            if (b.reversed) { const qreal t = p0; p0 = 1.0 - p1; p1 = 1.0 - t; }
            qreal x0, x1, y0, y1;
            if (b.edge == "all") {
                x0 = p0; x1 = p1; y0 = 0.0; y1 = 1.0;
            } else if (vertical) {
                x0 = b.edge == "left" ? 0.0 : 1.0 - m_depth; x1 = x0 + m_depth; y0 = p0; y1 = p1;
            } else {
                y0 = b.edge == "top" ? 0.0 : 1.0 - m_depth; y1 = y0 + m_depth; x0 = p0; x1 = p1;
            }
            const int xa = qBound(0, int(x0 * w), w - 1), xb = qBound(xa + 1, int(std::lround(x1 * w)), w);
            const int ya = qBound(0, int(y0 * h), h - 1), yb = qBound(ya + 1, int(std::lround(y1 * h)), h);
            const int step = (xb - xa) * (yb - ya) > 4000 ? 2 : 1;   // whole-screen zones: every other pixel
            double r = 0, g = 0, bl = 0, ws = 0;
            for (int y = ya; y < yb; y += step) {
                const auto *line = reinterpret_cast<const QRgb *>(img.constScanLine(y));
                for (int x = xa; x < xb; x += step) {
                    const QRgb px = line[x];
                    // brighter pixels weigh more, so small bright details still show
                    const double wt = qMax(qRed(px), qMax(qGreen(px), qBlue(px))) + 8.0;
                    r += qRed(px) * wt; g += qGreen(px) * wt; bl += qBlue(px) * wt; ws += wt;
                }
            }
            QVector3D c(float(r / ws), float(g / ws), float(bl / ws));
            const float grey = (c.x() + c.y() + c.z()) / 3.0f;
            for (int k = 0; k < 3; ++k) {
                const float v = qBound(0.0f, grey + (c[k] - grey) * float(m_saturation), 255.0f);
                c[k] = 255.0f * std::pow(v / 255.0f, float(m_gamma));
            }
            if (qMax(c.x(), qMax(c.y(), c.z())) < 10.0f) c = QVector3D();
            target << c;
        }
    }
    QList<QVector3D> &prev = m_smooth[d];
    const float alpha = float(1.0 - m_smoothing * 0.9);
    if (prev.size() != target.size()) prev = target;
    else
        for (int i = 0; i < target.size(); ++i) prev[i] += (target[i] - prev[i]) * alpha;
    QList<QColor> out;
    out.reserve(prev.size());
    for (const QVector3D &c : prev) out << QColor(int(c.x()), int(c.y()), int(c.z()));
    return out;
}

void SyncEngine::tick() {
    const qint64 now = m_clock.elapsed();
    QImage img;
    if (m_state == "running") {
        img = m_capture.latest(&m_serial);
        if (!img.isNull()) m_frame = img;
    }

    QList<Device *> targets = m_syncing;
    for (auto it = m_identify.begin(); it != m_identify.end();) {
        Device *d = it.key();
        if (it.value() <= now) {
            it = m_identify.erase(it);
            if (!m_syncing.contains(d)) release(d);
            else { m_smooth.remove(d); m_lastSent.remove(d); }
        } else {
            if (!targets.contains(d)) targets << d;
            ++it;
        }
    }

    for (Device *d : targets) {
        QList<QColor> colors;
        if (m_identify.contains(d)) colors = identifyPattern(d);
        else if (!img.isNull()) colors = sample(d, img);
        else continue;
        if (now - m_lastKeepAlive.value(d) > 10000) { d->streamKeepAlive(); m_lastKeepAlive[d] = now; }
        // each light gets frames only as fast as it can take them
        const qint64 minGap = 1000 / qMax(1, qMin(m_fps, d->maxStreamFps()));
        const qint64 since = now - m_lastSentAt.value(d);
        if (since < minGap - 3) continue;
        if (colors != m_lastSent.value(d) || since >= d->streamRepeatMs()) {
            d->streamFrame(colors);
            m_lastSent[d] = colors;
            m_lastSentAt[d] = now;
        }
    }

    if (m_preview && now - m_lastPreview > 100) {
        m_lastPreview = now;
        rebuildStrips();
        emit previewChanged();
    }
    updateTimer();
}

void SyncEngine::rebuildStrips() {
    QVariantList strips;
    QStringList edges;
    QHash<QString, int> slots_;
    for (Device *d : m_devices->devices()) {
        if (!takesPart(d)) continue;
        const QList<QColor> sent = m_lastSent.value(d);
        int offset = 0;
        for (const Bar &b : d->bars()) {
            QStringList colors;
            const int shown = qMin(b.count, 40);   // long LED strips are drawn in 40 blocks
            for (int i = 0; i < shown; ++i) {
                const int j = b.count * i / shown;
                const int seg = offset + (b.reversed ? b.count - 1 - j : j);
                colors << (seg < sent.size() ? sent[seg].name() : QString());
            }
            offset += b.count;
            // whole-screen bulbs are drawn as small swatches under the screen
            const QString edge = b.edge == "all" ? "bottom" : b.edge;
            if (b.edge != "all" && !edges.contains(b.edge)) edges << b.edge;
            strips << QVariantMap{{"edge", edge}, {"whole", b.edge == "all"}, {"slot", slots_[edge]++}, {"name", d->name()}, {"colors", colors}};
        }
    }
    m_strips = strips;
    m_usedEdges = edges;
}
