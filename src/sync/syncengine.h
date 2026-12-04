#pragma once
#include "audiocapture.h"
#include "portalcapture.h"
#include "syncprofiles.h"
#include "core/device.h"
#include <QColor>
#include <QElapsedTimer>
#include <QHash>
#include <QImage>
#include <QObject>
#include <QSize>
#include <QVector3D>
#include <QTimer>
#include <QVariantList>

class Config;
class Device;
class DeviceManager;

// Screen sync (DreamView): samples the screen edges and streams per-segment colours.
// The source can also be the music the computer plays, or both: screen colours whose
// brightness follows the music. Also runs the "identify" test pattern used to check where a
// light sits.
class SyncEngine : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool active READ active NOTIFY stateChanged)
    Q_PROPERTY(QString state READ state NOTIFY stateChanged)
    Q_PROPERTY(QString error READ error NOTIFY stateChanged)
    Q_PROPERTY(int captureFps READ captureFps NOTIFY statsChanged)
    Q_PROPERTY(int lightCount READ lightCount NOTIFY stateChanged)
    Q_PROPERTY(QSize sourceSize READ sourceSize NOTIFY statsChanged)
    Q_PROPERTY(int brightness READ brightness WRITE setBrightness NOTIFY settingsChanged)
    Q_PROPERTY(qreal saturation READ saturation WRITE setSaturation NOTIFY settingsChanged)
    Q_PROPERTY(qreal smoothing READ smoothing WRITE setSmoothing NOTIFY settingsChanged)
    Q_PROPERTY(qreal depth READ depth WRITE setDepth NOTIFY settingsChanged)
    Q_PROPERTY(qreal gamma READ gamma WRITE setGamma NOTIFY settingsChanged)
    Q_PROPERTY(QString source READ source WRITE setSource NOTIFY settingsChanged)
    Q_PROPERTY(QString musicMode READ musicMode WRITE setMusicMode NOTIFY settingsChanged)
    Q_PROPERTY(qreal sensitivity READ sensitivity WRITE setSensitivity NOTIFY settingsChanged)
    Q_PROPERTY(QVariantMap music READ music NOTIFY previewChanged)
    Q_PROPERTY(int fps READ fps NOTIFY settingsChanged)
    Q_PROPERTY(SyncProfiles *profiles READ profiles CONSTANT)
    Q_PROPERTY(bool previewEnabled READ previewEnabled WRITE setPreviewEnabled NOTIFY settingsChanged)
    Q_PROPERTY(QVariantList strips READ strips NOTIFY previewChanged)
    Q_PROPERTY(QStringList usedEdges READ usedEdges NOTIFY previewChanged)
public:
    SyncEngine(Config *config, DeviceManager *devices, QObject *parent = nullptr);

    bool active() const { return m_state == "running" || m_state == "starting"; }
    QString state() const { return m_state; }
    QString error() const { return m_error; }
    int captureFps() const { return m_captureFps; }
    int lightCount() const { return m_syncing.size(); }
    QSize sourceSize() const { return m_source; }
    quint64 skippedFrames() const { return m_capture.skippedFrames(); }
    int brightness() const { return m_brightness; }
    qreal saturation() const { return m_saturation; }
    qreal smoothing() const { return m_smoothing; }
    qreal depth() const { return m_depth; }
    qreal gamma() const { return m_gamma; }
    QString source() const { return m_input; }
    QString musicMode() const { return m_musicMode; }
    qreal sensitivity() const { return m_sensitivity; }
    QVariantMap music() const { return m_musicView; }
    MusicLevels musicLevels() const { return m_music; }
    bool listening() const { return m_audio.running(); }
    int fps() const { return m_fps; }
    SyncProfiles *profiles() const { return m_profiles; }
    bool previewEnabled() const { return m_preview; }
    QVariantList strips() const { return m_strips; }
    QStringList usedEdges() const { return m_usedEdges; }
    QImage previewImage() const { return m_frame; }

    void setBrightness(int v);
    void setSaturation(qreal v);
    void setSmoothing(qreal v);
    void setDepth(qreal v);
    void setGamma(qreal v);
    void setSource(const QString &v);        // screen | music | both
    void setMusicMode(const QString &v);     // spectrum | pulse | glow
    void setSensitivity(qreal v);
    void setPreviewEnabled(bool v);
    // A whole set of settings at once (a profile): brightness, saturation, smoothing, depth,
    // gamma, fps; missing keys stay as they are.
    void applySettings(const QJsonObject &s);
    // Only these light ids take part (still only lights set to follow the screen); empty = all of them.
    void setLightFilter(const QStringList &ids);
    QStringList lightFilter() const { return m_only; }
    bool takesPart(Device *d) const;

    Q_INVOKABLE void start();
    Q_INVOKABLE void stop();
    Q_INVOKABLE void toggle();
    Q_INVOKABLE void forgetScreen();
    Q_INVOKABLE void identify(QObject *device);
    // places every light part that sits on an edge: sides | top | ring
    Q_INVOKABLE void applyZonePreset(const QString &preset);
    void shutdown();   // blocking restore, for quit

signals:
    void stateChanged();
    void statsChanged();
    void settingsChanged();
    void previewChanged();

private:
    using Taken = Snapshot;
    void beginSync(int attempt);
    void verifyRestore(Device *d, Taken want, int attempt);
    static bool matches(Device *d, const Taken &want);
    void blink(Device *d, int step);
    void setState(const QString &s, const QString &error = {});
    void takeOver(Device *d, int brightness);
    void release(Device *d, bool blocking = false);
    void tick();
    void updateTimer();
    void rebuildStrips();
    void saveSettings();
    QList<QColor> sample(Device *d, const QImage &img);
    QList<QColor> identifyPattern(Device *d) const;
    QList<QColor> smoothed(Device *d, const QList<QVector3D> &target, float alpha);
    bool needsScreen() const { return m_input != "music"; }
    bool needsAudio() const { return m_input != "screen"; }
    void updateInputs();
    void updateMusic(qint64 now);
    QList<QColor> musicColors(Device *d);

    Config *m_config;
    DeviceManager *m_devices;
    PortalCapture m_capture;
    AudioCapture m_audio;
    QTimer m_timer, m_statsTimer;
    QString m_state = "off", m_error;
    QHash<Device *, Taken> m_taken;
    QHash<Device *, qint64> m_lastKeepAlive;
    QHash<Device *, Taken> m_restoring;   // state a light is still being put back to
    QList<Device *> m_syncing;
    QHash<Device *, qint64> m_identify;            // device -> end time (ms since m_clock start)
    QHash<Device *, QList<QVector3D>> m_smooth;
    // Screen capture now and then hands over a single frame far darker than the ones around it
    // (seen while content changes); sent on, it blinks the lights. A sudden darkening waits for
    // the next captured frame (or 120 ms) to confirm it.
    struct DipGuard {
        QList<QVector3D> target;   // last accepted sample
        float sum = 0;
        bool pending = false;
        qint64 since = 0;
        quint64 serial = 0;
    };
    QHash<Device *, DipGuard> m_dipGuard;
    QHash<Device *, QList<QColor>> m_lastSent;
    QHash<Device *, qint64> m_lastSentAt;
    QElapsedTimer m_clock;
    QImage m_frame;
    QSize m_source;
    quint64 m_serial = 0, m_serialAtStats = 0;
    qint64 m_lastEnable = 0, m_lastPreview = 0;
    int m_captureFps = 0, m_brightness = 100, m_fps = 30;
    qreal m_saturation = 1.4, m_smoothing = 0.6, m_depth = 0.12, m_gamma = 1.2;
    bool m_preview = false;
    QString m_input = "screen", m_musicMode = "spectrum";
    qreal m_sensitivity = 1.0;
    MusicLevels m_music;
    QVariantMap m_musicView;
    quint64 m_beatsSeen = 0;
    qint64 m_lastMusicAt = 0;
    int m_paletteStep = 0;
    float m_flash = 0, m_idle = 1, m_hue = 0;
    SyncProfiles *m_profiles = nullptr;
    QStringList m_only;
    QVariantList m_strips;
    QStringList m_usedEdges;
};
