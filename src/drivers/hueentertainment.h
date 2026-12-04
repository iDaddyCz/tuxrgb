#pragma once
#include <QColor>
#include <QHash>
#include <QJsonDocument>
#include <QObject>
#include <QPointer>
#include <QSet>
#include <QVariantList>
#include <functional>

class HueDriver;
class HueDevice;
class HueSession;
class QNetworkReply;

// Screen sync through the Hue Entertainment API: the person picks one entertainment area per
// bridge (made in the Hue app); while sync runs, the lights in it get their colours over a DTLS
// stream at up to 25 updates a second instead of the bridge's ~10 REST commands a second in
// total. Lights outside the area, and bridges paired before TuxRGB asked for a client key,
// keep the REST path.
class HueEntertainment : public QObject {
    Q_OBJECT
    // [{id, host, hasKey, area, status, areas: [{id, name, lights}]}]
    Q_PROPERTY(QVariantList bridges READ bridges NOTIFY changed)
    Q_PROPERTY(bool needsPairing READ needsPairing NOTIFY changed)
public:
    explicit HueEntertainment(HueDriver *drv);
    QVariantList bridges() const;
    bool needsPairing() const;   // a bridge was paired without a client key
    Q_INVOKABLE void reload();   // read the entertainment areas of every bridge again
    Q_INVOKABLE void selectArea(const QString &bridgeId, const QString &areaId);   // empty: none
    Q_INVOKABLE void pairAgain(const QString &bridgeId);

    // for HueDevice
    bool covers(const HueDevice *d) const;      // its colours go over the stream
    int channelCount(const HueDevice *d) const; // channels of this light in the chosen area
    void begin(HueDevice *d);
    bool frame(HueDevice *d, const QList<QColor> &colors, int brightness);
    // false: the light isn't streamed, restore it yourself. true: restore runs once the area stopped.
    bool end(HueDevice *d, std::function<void()> restore);

    using ClipDone = std::function<void(bool ok, int status, const QJsonDocument &doc, QNetworkReply *reply)>;
    // A request to the bridge's CLIP v2 API (HTTPS; the certificate must name the bridge id).
    void clip(const QString &bridgeId, const QByteArray &verb, const QString &path, const QJsonDocument &body, ClipDone done);
    QString areaId(const QString &bridgeId) const;
    QList<quint8> channels(const QString &bridgeId, const QString &lightId) const;
    void setStatus(const QString &bridgeId, const QString &status);
    HueDriver *driver() const { return m_hue; }

signals:
    void changed();

private:
    struct Area { QString id, name; QHash<QString, QList<quint8>> channels; };   // v1 light id -> channel ids
    void load(const QString &bridgeId);
    HueSession *session(const QString &bridgeId);
    HueDriver *m_hue;
    QHash<QString, QList<Area>> m_areas;   // by bridge id
    QSet<QString> m_loading;
    QHash<QString, QString> m_status;
    QHash<QString, HueSession *> m_sessions;
};
