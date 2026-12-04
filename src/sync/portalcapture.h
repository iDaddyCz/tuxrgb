#pragma once
#include <atomic>
#include <QDBusObjectPath>
#include <QImage>
#include <QMutex>
#include <QObject>
#include <QVariantMap>

// Screen capture through xdg-desktop-portal ScreenCast and PipeWire. Works on any desktop
// that ships the portal (KDE, GNOME, wlroots, X11). Frames are reduced to about 320 px wide
// on the PipeWire thread; latest() hands out the newest one.
class PortalCapture : public QObject {
    Q_OBJECT
public:
    explicit PortalCapture(QObject *parent = nullptr);
    ~PortalCapture() override;

    void start(const QString &restoreToken, int maxFps);
    void stop();
    bool running() const { return m_step != Idle; }
    QImage latest(quint64 *serial = nullptr);
    QSize sourceSize();
    // buffers the compositor sent without a usable picture, ignored since the stream began
    quint64 skippedFrames() const { return m_skipped; }

    // called from the PipeWire thread
    void pushFrame(const QImage &img, const QSize &source);
    void streamBroken(const QString &why);

signals:
    void started(const QString &restoreToken);
    void failed(const QString &message);

private slots:
    void onResponse(uint code, const QVariantMap &results);

private:
    enum Step { Idle, Creating, Selecting, Starting, Streaming };
    QString request(const QString &method, const QVariantList &args, QVariantMap options);
    void fail(const QString &message);
    void openStream(uint node);

    struct Pw;
    Pw *m_pw = nullptr;
    std::atomic<quint64> m_skipped{0};
    Step m_step = Idle;
    QString m_requestPath, m_restoreToken;
    QDBusObjectPath m_session;
    int m_fps = 30, m_counter = 0;
    QMutex m_mutex;
    QImage m_image;
    QSize m_source;
    quint64 m_serial = 0;
};
