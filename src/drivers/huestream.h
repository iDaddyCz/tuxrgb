#pragma once
#include <QByteArray>
#include <QHostAddress>
#include <QList>
#include <QObject>
#include <QTimer>
#include <QUdpSocket>

class QDtls;

// Hue Entertainment API v2 streaming: HueStream packets and the DTLS 1.2 PSK link to the
// bridge (UDP 2100) they travel over. No other TuxRGB code is needed here, so the self-test
// program can check both without a bridge.
namespace huestream {
constexpr quint16 kPort = 2100;
constexpr int kMaxChannels = 20;   // the bridge takes at most 20 channels per packet

struct Channel { quint8 id; quint16 r, g, b; };

// "HueStream", version 2.0, sequence, 2 reserved, colour space (0 = RGB), 1 reserved,
// the entertainment configuration id as 36 ASCII characters, then per channel its id and
// red, green, blue as 16-bit big-endian numbers.
QByteArray packet(quint8 sequence, const QByteArray &areaId, const QList<Channel> &channels);
}

// A client DTLS 1.2 connection with a pre-shared key and the one cipher the bridge accepts,
// TLS_PSK_WITH_AES_128_GCM_SHA256.
class DtlsPskLink : public QObject {
    Q_OBJECT
public:
    explicit DtlsPskLink(QObject *parent = nullptr);
    ~DtlsPskLink() override;
    void open(const QHostAddress &host, quint16 port, const QByteArray &identity, const QByteArray &key);
    bool isOpen() const;
    bool send(const QByteArray &datagram);
    void close();   // sends close_notify when the connection was up

signals:
    void opened();
    void failed(const QString &why);

private:
    void readPending();
    void fail(const QString &why);
    QUdpSocket m_socket;
    QDtls *m_dtls = nullptr;
    QByteArray m_identity, m_key;
    QTimer m_giveUp;
};
