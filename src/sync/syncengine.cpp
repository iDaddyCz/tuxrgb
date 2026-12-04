#include "syncengine.h"
#include "core/config.h"
#include "core/device.h"
#include "core/devicemanager.h"
#include <QDebug>
#include <QEventLoop>
#include <QJsonObject>
#include <QPointer>
#include <QThread>
#include <algorithm>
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
    m_input = s.value("source").toString("screen");
    if (m_input != "music" && m_input != "both") m_input = "screen";
    m_musicMode = s.value("musicMode").toString("spectrum");
    if (m_musicMode != "pulse" && m_musicMode != "glow") m_musicMode = "spectrum";
    m_sensitivity = qBound(0.25, s.value("sensitivity").toDouble(1.0), 3.0);
    m_audio.setSensitivity(float(m_sensitivity));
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
        m_audio.stop();
        const auto syncing = m_syncing;
        m_syncing.clear();
        for (Device *d : syncing)
            if (!m_identify.contains(d)) release(d);
        m_statsTimer.stop();
        setState("error", message);
        updateTimer();
    });

    // without sound the music modes idle gently; only music alone has nothing else to show
    connect(&m_audio, &AudioCapture::failed, this, [this](const QString &message) {
        if (m_input == "music" && active()) {
            stop();
            setState("error", tr("Music sync stopped: %1").arg(message));
        }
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
        m_dipGuard.remove(d);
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
        {"smoothing", m_smoothing}, {"depth", m_depth}, {"gamma", m_gamma}, {"fps", m_fps},
        {"source", m_input}, {"musicMode", m_musicMode}, {"sensitivity", m_sensitivity}});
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

void SyncEngine::setSource(const QString &v) {
    if ((v != "screen" && v != "music" && v != "both") || v == m_input) return;
    m_input = v;
    updateInputs();
    saveSettings();
}

void SyncEngine::setMusicMode(const QString &v) {
    if ((v != "spectrum" && v != "pulse" && v != "glow") || v == m_musicMode) return;
    m_musicMode = v;
    saveSettings();
}

void SyncEngine::setSensitivity(qreal v) {
    m_sensitivity = qBound(0.25, v, 3.0);
    m_audio.setSensitivity(float(m_sensitivity));
    saveSettings();
}

// Switching the source while sync runs keeps the lights taken over and only starts or stops
// the captures, so nothing flashes back to its old state in between.
void SyncEngine::updateInputs() {
    if (!active()) return;
    if (needsAudio()) {
        if (!m_audio.running()) { m_beatsSeen = 0; m_audio.start(); }
    } else {
        m_audio.stop();
    }
    if (needsScreen()) {
        if (!m_capture.running()) m_capture.start(m_config->value("restoreToken").toString(), m_fps);
    } else if (m_capture.running()) {
        m_capture.stop();
        m_frame = QImage();
        m_captureFps = 0;
        emit statsChanged();
    }
    if (m_state == "starting" && !needsScreen()) beginSync(0);   // no screen share to wait for
}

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
    if (needsAudio()) {
        m_beatsSeen = 0;
        if (!m_audio.start()) {
            m_syncing.clear();
            setState("error", tr("Could not listen to the computer's sound (PipeWire)"));
            return;
        }
    }
    // music alone never asks to share the screen
    if (needsScreen()) m_capture.start(m_config->value("restoreToken").toString(), m_fps);
    else beginSync(0);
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
    m_audio.stop();
    m_statsTimer.stop();
    const auto syncing = m_syncing;
    m_syncing.clear();
    for (Device *d : syncing)
        if (!m_identify.contains(d)) release(d);
    m_frame = QImage();
    m_captureFps = 0;
    m_music = MusicLevels();
    m_musicView.clear();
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
    m_audio.stop();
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
    m_dipGuard.remove(d);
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
    m_dipGuard.remove(d);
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
        const qreal depth = b.depth > 0 ? b.depth : m_depth, span = b.end - b.start;
        for (int i = 0; i < b.count; ++i) {
            qreal p0 = qreal(i) / b.count, p1 = qreal(i + 1) / b.count;
            if (b.reversed) { const qreal t = p0; p0 = 1.0 - p1; p1 = 1.0 - t; }
            // the part covers only its zone of the edge
            p0 = b.start + p0 * span;
            p1 = b.start + p1 * span;
            qreal x0, x1, y0, y1;
            if (b.edge == "all") {
                x0 = p0; x1 = p1; y0 = 0.0; y1 = 1.0;
            } else if (vertical) {
                x0 = b.edge == "left" ? 0.0 : 1.0 - depth; x1 = x0 + depth; y0 = p0; y1 = p1;
            } else {
                y0 = b.edge == "top" ? 0.0 : 1.0 - depth; y1 = y0 + depth; x0 = p0; x1 = p1;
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
    float sum = 0;
    for (const QVector3D &c : target) sum += c.x() + c.y() + c.z();
    DipGuard &g = m_dipGuard[d];
    if (g.target.size() == target.size() && g.sum > 150.0f && sum < g.sum * 0.45f) {
        const qint64 now = m_clock.elapsed();
        if (!g.pending) { g.pending = true; g.since = now; g.serial = m_serial; }
        if (m_serial == g.serial && now - g.since < 120) target = g.target;   // not confirmed yet
        else { g.pending = false; g.target = target; g.sum = sum; }           // still dark: it is real
    } else {
        if (g.pending) qInfo().noquote() << "sync: ignored a one-frame dark dip on" << d->name();
        g.pending = false;
        g.target = target;
        g.sum = sum;
    }
    return smoothed(d, target, float(1.0 - m_smoothing * 0.9));
}

QList<QColor> SyncEngine::smoothed(Device *d, const QList<QVector3D> &target, float alpha) {
    QList<QVector3D> &prev = m_smooth[d];
    if (prev.size() != target.size()) prev = target;
    else
        for (int i = 0; i < target.size(); ++i) prev[i] += (target[i] - prev[i]) * alpha;
    QList<QColor> out;
    out.reserve(prev.size());
    for (const QVector3D &c : prev) out << QColor(int(c.x()), int(c.y()), int(c.z()));
    return out;
}

// Beats, flash and the fade between music and the idle glow, once per tick for all lights.
void SyncEngine::updateMusic(qint64 now) {
    const float dt = m_lastMusicAt ? qBound(0.0f, (now - m_lastMusicAt) / 1000.0f, 0.2f) : 0.0f;
    m_lastMusicAt = now;
    m_music = m_audio.levels();
    if (m_music.beats > m_beatsSeen && !m_music.silent) {
        m_flash = 1.0f;
        ++m_paletteStep;
        m_hue = std::fmod(m_hue + 0.07f, 1.0f);
    }
    m_beatsSeen = m_music.beats;
    m_flash *= std::exp(-dt / 0.16f);
    // into the idle glow slowly, back to the music fast
    const float idle = m_music.silent ? 1.0f : 0.0f;
    m_idle += (idle - m_idle) * qMin(1.0f, dt / (m_music.silent ? 1.5f : 0.2f));
    m_hue = std::fmod(m_hue + dt * 0.012f, 1.0f);
}

// Spectrum: each part runs from bass (red, at the bottom or left end) to treble (violet).
// Pulse: whole parts flash the next palette colour on every beat. Glow: a slowly turning
// colour whose brightness follows the loudness. Silence fades to a dim, slowly turning glow,
// never to black: Govee bars blink when they get black frames.
QList<QColor> SyncEngine::musicColors(Device *d) {
    static const float kPalette[] = {0.92f, 0.0f, 0.08f, 0.39f, 0.52f, 0.62f, 0.76f};
    constexpr int kColors = int(std::size(kPalette));
    const MusicLevels &m = m_music;
    const float breathe = 0.16f + 0.04f * std::sin(m_clock.elapsed() / 1000.0f * 0.9f);
    QList<QVector3D> target;
    int part = 0;
    for (const Bar &b : d->bars()) {
        for (int i = 0; i < b.count; ++i) {
            const qreal p = (i + 0.5) / b.count;
            const qreal pos = b.reversed ? 1.0 - p : p;   // 0 = top or left end
            const float t = float(b.edge == "left" || b.edge == "right" ? 1.0 - pos : pos);
            QColor live;
            if (m_musicMode == "pulse") {
                const float v = 0.14f + 0.86f * qMax(m_flash, m.bass * 0.45f);
                live = QColor::fromHsvF(kPalette[(m_paletteStep + part) % kColors], 1.0f, v);
            } else if (m_musicMode == "glow") {
                const float v = 0.15f + 0.85f * qMax(m.level, m_flash * 0.6f);
                live = QColor::fromHsvF(std::fmod(m_hue + 0.08f * t + 1.0f, 1.0f), 0.9f, v);
            } else if (b.count == 1) {   // a single bulb mixes the three ranges
                const QVector3D mix(m.bass, m.mid * 0.8f, m.treble);
                const float peak = qMax(mix.x(), qMax(mix.y(), mix.z()));
                const float v = 0.08f + 0.92f * qMax(m.level, peak);
                live = peak > 0.01f ? QColor::fromRgbF(mix.x() / peak * v, mix.y() / peak * v, mix.z() / peak * v)
                                    : QColor::fromHsvF(0.0f, 1.0f, 0.08f);
            } else {
                const float x = t * (MusicLevels::kBands - 1);
                const int i0 = qMin(int(x), MusicLevels::kBands - 2);
                const float level = m.bands[i0] + (m.bands[i0 + 1] - m.bands[i0]) * (x - i0);
                live = QColor::fromHsvF(0.78f * t, 1.0f, 0.05f + 0.95f * level);
            }
            const QColor idle = QColor::fromHsvF(std::fmod(m_hue + 0.1f * t, 1.0f), 0.85f, breathe);
            const QVector3D a(live.redF(), live.greenF(), live.blueF()), z(idle.redF(), idle.greenF(), idle.blueF());
            target << (a + (z - a) * m_idle) * 255.0f;
        }
        ++part;
    }
    return smoothed(d, target, float(1.0 - m_smoothing * 0.6));
}

void SyncEngine::tick() {
    const qint64 now = m_clock.elapsed();
    QImage img;
    const bool running = m_state == "running";
    if (running && needsScreen()) {
        img = m_capture.latest(&m_serial);
        if (!img.isNull()) m_frame = img;
    }
    if (running && needsAudio()) updateMusic(now);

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
        else if (!running) continue;
        else if (m_input == "music") colors = musicColors(d);
        else if (!img.isNull()) {
            colors = sample(d, img);
            if (m_input == "both") {   // screen colours, brightness following the music
                const float live = qMin(1.0f, 0.3f + 0.7f * m_music.level + 0.35f * m_flash);
                const float f = m_idle + (1.0f - m_idle) * live;
                for (QColor &c : colors) c = QColor(int(c.red() * f), int(c.green() * f), int(c.blue() * f));
            }
        } else continue;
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
        if (running && needsAudio()) {
            QVariantList bands;
            for (float v : m_music.bands) bands << v;
            m_musicView = {{"bands", bands}, {"bass", m_music.bass}, {"mid", m_music.mid}, {"treble", m_music.treble},
                           {"level", m_music.level}, {"silent", m_music.silent}, {"beat", m_flash}};
        }
        rebuildStrips();
        emit previewChanged();
    }
    updateTimer();
}

// One entry per light part, for the preview and the zone editor. Parts on the same edge share
// a lane (the row of strips next to the screen) when their zones don't overlap.
void SyncEngine::rebuildStrips() {
    QVariantList strips;
    QStringList edges;
    QHash<QString, QList<QList<QPair<qreal, qreal>>>> lanes;   // edge -> lanes -> zones in it
    auto lane = [&lanes](const QString &edge, qreal start, qreal end) {
        auto &list = lanes[edge];
        for (int i = 0; i < list.size(); ++i) {
            const bool free = std::none_of(list[i].cbegin(), list[i].cend(),
                [&](const QPair<qreal, qreal> &z) { return start < z.second - 0.001 && z.first < end - 0.001; });
            if (free) { list[i] << qMakePair(start, end); return i; }
        }
        list.append({qMakePair(start, end)});
        return int(list.size()) - 1;
    };
    QList<QVariantMap> whole;
    for (Device *d : m_devices->devices()) {
        if (!takesPart(d)) continue;
        const QList<QColor> sent = m_lastSent.value(d);
        int offset = 0;
        for (int bi = 0; bi < d->bars().size(); ++bi) {
            const Bar &b = d->bars()[bi];
            QStringList colors;
            const int shown = qMin(b.count, 40);   // long LED strips are drawn in 40 blocks
            for (int i = 0; i < shown; ++i) {
                const int j = b.count * i / shown;
                const int seg = offset + (b.reversed ? b.count - 1 - j : j);
                colors << (seg < sent.size() ? sent[seg].name() : QString());
            }
            offset += b.count;
            QVariantMap s{{"edge", b.edge == "all" ? "bottom" : b.edge}, {"whole", b.edge == "all"}, {"name", d->name()},
                          {"colors", colors}, {"device", QVariant::fromValue<QObject *>(d)}, {"bar", bi},
                          {"parts", int(d->bars().size())}, {"count", b.count}, {"reversed", b.reversed},
                          {"start", b.start}, {"end", b.end}, {"depth", b.depth}};
            // whole-screen bulbs are drawn as small swatches under the screen, below the bottom parts
            if (b.edge == "all") { whole << s; continue; }
            if (!edges.contains(b.edge)) edges << b.edge;
            s["slot"] = lane(b.edge, b.start, b.end);
            strips << s;
        }
    }
    for (QVariantMap &s : whole) {
        s["slot"] = lane("bottom", 0.0, 1.0);
        strips << s;
    }
    m_strips = strips;
    m_usedEdges = edges;
}

// Quick layouts for every part that sits on an edge (whole-screen bulbs stay as they are).
// sides: alternately left and right, each the full height. top: side by side along the top.
// ring: clockwise from the bottom left, each edge shared by its parts. A ring made of one long
// LED strip is cut into four parts, one per edge.
void SyncEngine::applyZonePreset(const QString &preset) {
    if (preset != "sides" && preset != "top" && preset != "ring") return;
    QList<QPair<Device *, int>> parts;
    for (Device *d : m_devices->devices())
        if (d->inSync() && d->canSync())
            for (int i = 0; i < d->bars().size(); ++i)
                if (d->bars()[i].edge != "all") parts << qMakePair(d, i);
    if (parts.isEmpty()) return;

    if (preset == "ring" && parts.size() == 1 && parts[0].first->editableBars()
        && parts[0].first->bars()[parts[0].second].count >= 8 && parts[0].first->bars().size() <= 5) {
        Device *d = parts[0].first;
        QList<Bar> bars = d->bars();
        const int at = parts[0].second, n = bars.takeAt(at).count;
        const qreal aspect = m_source.isValid() ? qreal(m_source.width()) / m_source.height() : 16.0 / 9.0;
        const int side = qMax(1, int(std::lround(n * 0.5 / (1.0 + aspect))));
        const int across = qMax(1, (n - 2 * side) / 2);
        // the strip runs clockwise: up the left, along the top, down the right, back along the
        // bottom; the four parts take its place, so the LED order stays the same
        const QList<Bar> ring{Bar{"left", true, side}, Bar{"top", false, across}, Bar{"right", false, side},
                              Bar{"bottom", true, qMax(1, n - 2 * side - across)}};
        for (int i = 0; i < ring.size(); ++i) bars.insert(at + i, ring[i]);
        d->setBars(bars);
        return;
    }

    static const QStringList ring{"left", "top", "right", "bottom"};
    QHash<QString, QList<int>> onEdge;   // edge -> indexes into parts, in clockwise order
    for (int k = 0; k < parts.size(); ++k)
        onEdge[preset == "sides" ? (k % 2 ? "right" : "left") : preset == "top" ? "top" : ring[k * 4 / parts.size()]] << k;
    QHash<Device *, QList<Bar>> changed;
    for (auto it = onEdge.cbegin(); it != onEdge.cend(); ++it) {
        const QList<int> &list = it.value();
        const qreal n = list.size();
        for (int j = 0; j < list.size(); ++j) {
            Device *d = parts[list[j]].first;
            if (!changed.contains(d)) changed[d] = d->bars();
            Bar &b = changed[d][parts[list[j]].second];
            b.edge = it.key();
            b.start = 0.0;
            b.end = 1.0;
            if (preset != "sides") {
                // clockwise: the left edge fills from the bottom up, the bottom from right to left
                const bool backwards = it.key() == "left" || it.key() == "bottom";
                b.start = backwards ? 1.0 - (j + 1) / n : j / n;
                b.end = backwards ? 1.0 - j / n : (j + 1) / n;
            }
        }
    }
    for (auto it = changed.cbegin(); it != changed.cend(); ++it) it.key()->setBars(it.value());
}
