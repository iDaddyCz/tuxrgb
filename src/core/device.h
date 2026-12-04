#pragma once
#include <QColor>
#include <QElapsedTimer>
#include <QJsonObject>
#include <QObject>
#include <QTimer>
#include <QVariantList>
#include <functional>

class Driver;

// One group of LEDs in a light, mapped to a screen edge for screen sync.
// edge: left | right | top | bottom | all (whole screen, for bulbs and lamps)
struct Bar {
    QString edge = "all";
    bool reversed = false;   // first LED at the bottom (vertical) or right (horizontal) end
    int count = 1;
    qreal start = 0.0, end = 1.0;   // the stretch of the edge it covers; 0 = top or left end
    qreal depth = 0.0;              // how far into the screen it samples; 0 = the sync setting
    bool operator==(const Bar &) const = default;
};

// A light's state, taken before sync or a test pattern so it can be put back afterwards.
struct Snapshot {
    bool known = false;
    bool on = false;
    int brightness = 100;
    QColor color = Qt::white;
    int colorTemp = 0;       // kelvin; 0 = colour mode
};

// Base class for every light, whatever the brand. Setters update the shown state at once and
// queue the command; drivers implement the send* hooks and report what the light says back.
class Device : public QObject {
    Q_OBJECT
    Q_PROPERTY(QString id READ id CONSTANT)
    Q_PROPERTY(QString brand READ brand CONSTANT)
    Q_PROPERTY(QString brandTitle READ brandTitle CONSTANT)
    Q_PROPERTY(QString kind READ kind NOTIFY changed)
    Q_PROPERTY(QString name READ name WRITE setName NOTIFY changed)
    Q_PROPERTY(QString model READ model NOTIFY changed)
    Q_PROPERTY(QString modelCode READ modelCode NOTIFY changed)
    Q_PROPERTY(QString address READ address NOTIFY changed)
    Q_PROPERTY(QString note READ note NOTIFY changed)
    Q_PROPERTY(QString nameSource READ nameSource NOTIFY changed)
    Q_PROPERTY(bool online READ online NOTIFY changed)
    Q_PROPERTY(bool on READ on WRITE setOn NOTIFY changed)
    Q_PROPERTY(int brightness READ brightness WRITE setBrightness NOTIFY changed)
    Q_PROPERTY(QColor color READ color WRITE setColor NOTIFY changed)
    Q_PROPERTY(int colorTemp READ colorTemp WRITE setColorTemp NOTIFY changed)
    Q_PROPERTY(int minKelvin READ minKelvin NOTIFY changed)
    Q_PROPERTY(int maxKelvin READ maxKelvin NOTIFY changed)
    Q_PROPERTY(bool canDim READ canDim NOTIFY changed)
    Q_PROPERTY(bool canColor READ canColor NOTIFY changed)
    Q_PROPERTY(bool canTemp READ canTemp NOTIFY changed)
    Q_PROPERTY(bool canSync READ canSync NOTIFY changed)
    Q_PROPERTY(bool editableBars READ editableBars NOTIFY changed)
    Q_PROPERTY(int ledCount READ ledCount NOTIFY changed)
    Q_PROPERTY(bool inSync READ inSync WRITE setInSync NOTIFY layoutChanged)
    Q_PROPERTY(QVariantList bars READ barsVariant NOTIFY layoutChanged)
    Q_PROPERTY(bool busy READ busy NOTIFY changed)
    Q_PROPERTY(QVariantList sceneList READ scenes NOTIFY scenesChanged)
    Q_PROPERTY(bool canScenes READ canScenes NOTIFY scenesChanged)
public:
    enum Cap { Power = 1, Dim = 2, Color = 4, Temp = 8, Sync = 16, Segments = 32, EditBars = 64, Scenes = 128 };

    Device(Driver *driver, const QString &uid);

    QString id() const { return m_brand + "/" + m_uid; }
    QString uid() const { return m_uid; }
    QString brand() const { return m_brand; }
    QString brandTitle() const;
    Driver *driver() const { return m_driver; }
    QString kind() const { return m_kind; }
    QString name() const;
    QString model() const { return m_model; }
    QString modelCode() const { return m_modelCode; }
    QString address() const { return m_address; }
    QString note() const { return m_note; }
    bool online() const { return m_online; }
    bool on() const { return m_on; }
    int brightness() const { return m_brightness; }
    QColor color() const { return m_color; }
    int colorTemp() const { return m_colorTemp; }
    int minKelvin() const { return m_minKelvin; }
    int maxKelvin() const { return m_maxKelvin; }
    int caps() const { return m_caps | (canScenes() ? Scenes : 0); }
    bool canDim() const { return m_caps & Dim; }
    bool canColor() const { return m_caps & Color; }
    bool canTemp() const { return m_caps & Temp; }
    bool canSync() const { return m_caps & Sync; }
    bool editableBars() const { return m_caps & EditBars; }
    bool canScenes() const { return !scenes().isEmpty(); }
    int ledCount() const { return m_ledCount; }
    bool inSync() const { return m_inSync; }
    bool busy() const { return m_busy; }
    const QList<Bar> &bars() const { return m_bars; }
    int segmentCount() const;
    QVariantList barsVariant() const;
    qint64 statusAge() const { return m_statusAt.isValid() ? m_statusAt.elapsed() : -1; }
    Snapshot snapshot() const { return {statusAge() >= 0, m_on, m_brightness, m_color, m_colorTemp}; }

    void setName(const QString &n);
    // A name another system gave this light (Home Assistant); used until the person renames it here.
    void setExternalName(const QString &n, const QString &source);
    QString externalName() const { return m_externalName; }
    QString nameSource() const { return m_userName.isEmpty() && !m_externalName.isEmpty() ? m_externalSource : QString(); }
    // The hardware address as 12 lower-case hex digits, when the light's id is based on it.
    virtual QString macAddress() const;
    void setOn(bool v);
    void setBrightness(int v);
    void setColor(const QColor &c);
    void setColorTemp(int kelvin);
    void setInSync(bool v);
    Q_INVOKABLE void setBar(int index, const QString &edge, bool reversed);
    Q_INVOKABLE void setBarCount(int index, int count);
    Q_INVOKABLE void addBar();
    Q_INVOKABLE void removeBar(int index);
    // zone editor: where along an edge a part sits; written once when a drag ends
    Q_INVOKABLE void setBarZone(int index, const QString &edge, qreal start, qreal end, bool reversed);
    Q_INVOKABLE void setBarDepth(int index, qreal depth);
    void setBars(const QList<Bar> &bars);            // layout presets; counts change only where editable

    // --- scenes and effects stored in the light, its bridge or its cloud account ---
    // each entry: {id, name, category}; the list can arrive late (it is fetched) and change
    virtual QVariantList scenes() const { return m_scenes; }
    Q_INVOKABLE virtual void applyScene(const QString &id);
    QString findScene(const QString &idOrName) const;   // the scene's id, or empty
    // A list can come from another driver (a cloud account) while the light's own driver keeps
    // sending its commands; `apply` starts a scene there.
    void setScenes(const QVariantList &scenes, std::function<void(const QString &)> apply = {});
    // lights that can show a fixed colour per segment (not a live stream)
    virtual int paintableSegments() const { return 0; }
    virtual void setSegmentColors(const QList<QColor> &) {}

    // --- for the sync engine ---
    virtual int maxStreamFps() const { return 20; }
    // how often an unchanged frame is sent again; 0 = every frame slot, for lights that
    // fade out between frames when the stream pauses
    virtual int streamRepeatMs() const { return 500; }
    virtual void streamBegin(int brightness);          // take the light over
    virtual void streamFrame(const QList<QColor> &colors);   // one colour per segment
    virtual void streamKeepAlive() {}
    virtual void streamEnd(const Snapshot &restoreTo); // give it back
    virtual bool canVerifyRestore() const { return true; }
    virtual void restore(const Snapshot &s);
    void setBusy(bool v);

    // --- for drivers and the manager ---
    virtual void refresh() {}                        // ask the light for its state
    virtual void poll();                             // called every few seconds
    void reportState(bool on, int brightness, const QColor &color, int colorTemp);
    void reportOnline(bool v);
    void setAddress(const QString &a);
    void setModel(const QString &model, const QString &code = {});
    void setKind(const QString &k);
    void setCaps(int caps);
    void ensureSyncZone();
    void setKelvinRange(int min, int max);
    void setNote(const QString &n);
    void setLedCount(int n);                         // also sets a default layout if none was saved
    void setDefaultBars(const QList<Bar> &bars);     // used when nothing was saved
    void flushQueue();                               // blocking: send queued commands now (quit)
    QJsonObject toJson() const;
    void fromJson(const QJsonObject &o);
    int missedPolls = 0;

signals:
    void changed();
    void layoutChanged();
    void configChanged();
    void scenesChanged();

protected:
    virtual void sendPower(bool) {}
    virtual void sendBrightness(int) {}
    virtual void sendColor(const QColor &) {}
    virtual void sendColorTemp(int) {}
    virtual int commandGap(const QString &) const { return 150; }
    virtual void saveExtra(QJsonObject &) const {}
    virtual void loadExtra(const QJsonObject &) {}
    void enqueue(const QString &key, std::function<void()> fn, int gapMs = -1, bool coalesce = true);
    void noteSceneStarted();   // a scene switches the light on; shown at once, read back later
    static QColor average(const QList<QColor> &colors);

    Driver *m_driver;
    QString m_brand, m_uid;
    int m_streamBrightness = 100;

private:
    void pump();
    void hold() { m_hold.restart(); }
    struct Cmd { QString key; std::function<void()> fn; int gap; };
    QList<Cmd> m_queue;
    QTimer m_queueTimer;
    QString m_kind = "light", m_model, m_modelCode, m_userName, m_externalName, m_externalSource, m_address, m_note;
    bool m_online = false, m_on = false, m_inSync = false, m_busy = false, m_hasLayout = false;
    int m_brightness = 100, m_colorTemp = 0, m_caps = Power, m_minKelvin = 2000, m_maxKelvin = 9000, m_ledCount = 0;
    QColor m_color = Qt::white;
    QList<Bar> m_bars;
    QVariantList m_scenes;
    std::function<void(const QString &)> m_sceneApply;
    QElapsedTimer m_statusAt, m_hold;
};
