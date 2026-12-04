#include "huestream.h"
#include <QDtls>
#include <QSslCipher>
#include <QSslConfiguration>
#include <QSslPreSharedKeyAuthenticator>

namespace huestream {
QByteArray packet(quint8 sequence, const QByteArray &areaId, const QList<Channel> &channels) {
    QByteArray p;
    p.reserve(52 + 7 * int(channels.size()));
    p += "HueStream";
    p += char(2);   // version 2.0
    p += char(0);
    p += char(sequence);
    p += QByteArray(2, '\0');
    p += char(0);   // colour space: RGB
    p += char(0);
    p += areaId.left(36).leftJustified(36, '\0');
    for (const Channel &c : channels.mid(0, kMaxChannels)) {
        p += char(c.id);
        for (const quint16 v : {c.r, c.g, c.b}) {
            p += char(v >> 8);
            p += char(v & 0xff);
        }
    }
    return p;
}
}

DtlsPskLink::DtlsPskLink(QObject *parent) : QObject(parent) {
    m_giveUp.setSingleShot(true);
    connect(&m_giveUp, &QTimer::timeout, this, [this] { fail(tr("no DTLS answer from the bridge")); });
    connect(&m_socket, &QUdpSocket::readyRead, this, &DtlsPskLink::readPending);
}

DtlsPskLink::~DtlsPskLink() { delete m_dtls; }

void DtlsPskLink::open(const QHostAddress &host, quint16 port, const QByteArray &identity, const QByteArray &key) {
    close();
    m_identity = identity;
    m_key = key;
    const QSslCipher cipher("PSK-AES128-GCM-SHA256");
    if (cipher.isNull()) { fail(tr("this system's TLS library has no TLS_PSK_WITH_AES_128_GCM_SHA256")); return; }
    QSslConfiguration conf = QSslConfiguration::defaultDtlsConfiguration();
    conf.setProtocol(QSsl::DtlsV1_2);
    conf.setPeerVerifyMode(QSslSocket::VerifyNone);   // PSK: the shared key is the proof, there is no certificate
    conf.setCiphers({cipher});
    m_dtls = new QDtls(QSslSocket::SslClientMode);
    m_dtls->setDtlsConfiguration(conf);
    m_dtls->setPeer(host, port);
    connect(m_dtls, &QDtls::pskRequired, this, [this](QSslPreSharedKeyAuthenticator *a) {
        a->setIdentity(m_identity);
        a->setPreSharedKey(m_key);
    });
    connect(m_dtls, &QDtls::handshakeTimeout, this, [this] { if (m_dtls) m_dtls->handleTimeout(&m_socket); });
    m_socket.connectToHost(host, port);
    if (!m_socket.waitForConnected(1000) || !m_dtls->doHandshake(&m_socket)) {
        fail(m_dtls->dtlsErrorString());
        return;
    }
    m_giveUp.start(5000);
}

bool DtlsPskLink::isOpen() const { return m_dtls && m_dtls->isConnectionEncrypted(); }

bool DtlsPskLink::send(const QByteArray &datagram) {
    return isOpen() && m_dtls->writeDatagramEncrypted(&m_socket, datagram) == datagram.size();
}

void DtlsPskLink::readPending() {
    while (m_socket.hasPendingDatagrams()) {
        QByteArray d(qMax<qint64>(0, m_socket.pendingDatagramSize()), '\0');
        const qint64 n = m_socket.readDatagram(d.data(), d.size());
        if (n < 0 || !m_dtls) continue;
        d.resize(n);
        if (m_dtls->isConnectionEncrypted()) {
            m_dtls->decryptDatagram(&m_socket, d);   // the bridge sends no data, only alerts
            if (m_dtls->dtlsError() == QDtlsError::RemoteClosedConnectionError) { fail(tr("the bridge closed the stream")); return; }
            continue;
        }
        if (!m_dtls->doHandshake(&m_socket, d)) { fail(m_dtls->dtlsErrorString()); return; }
        if (m_dtls->isConnectionEncrypted()) {
            m_giveUp.stop();
            emit opened();
        }
    }
}

void DtlsPskLink::fail(const QString &why) {
    m_giveUp.stop();
    if (m_dtls) { m_dtls->deleteLater(); m_dtls = nullptr; }
    m_socket.abort();
    emit failed(why);
}

void DtlsPskLink::close() {
    m_giveUp.stop();
    if (m_dtls) {
        if (m_dtls->isConnectionEncrypted()) m_dtls->shutdown(&m_socket);
        delete m_dtls;
        m_dtls = nullptr;
    }
    m_socket.abort();
}
