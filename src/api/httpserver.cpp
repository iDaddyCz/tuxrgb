#include "httpserver.h"
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonArray>
#include <QTcpSocket>

namespace {
constexpr int kMaxHeader = 16 * 1024;
constexpr int kMaxBody = 1024 * 1024;
constexpr int kMaxConnections = 64;
constexpr int kIdleMs = 30000;
}

HttpConnection::HttpConnection(QTcpSocket *socket, QObject *parent) : QObject(parent), m_socket(socket) {
    socket->setParent(this);
    m_idle.setSingleShot(true);
    m_idle.setInterval(kIdleMs);
    connect(&m_idle, &QTimer::timeout, this, [this] { if (!m_streaming) m_socket->disconnectFromHost(); });
    connect(socket, &QTcpSocket::readyRead, this, &HttpConnection::readMore);
    connect(socket, &QTcpSocket::disconnected, this, [this] {
        emit closed(this);
        deleteLater();
    });
    m_idle.start();
}

QHostAddress HttpConnection::peer() const { return m_socket->peerAddress(); }

QByteArray HttpConnection::reason(int s) {
    switch (s) {
    case 200: return "OK";
    case 202: return "Accepted";
    case 204: return "No Content";
    case 400: return "Bad Request";
    case 401: return "Unauthorized";
    case 403: return "Forbidden";
    case 404: return "Not Found";
    case 405: return "Method Not Allowed";
    case 409: return "Conflict";
    case 411: return "Length Required";
    case 413: return "Payload Too Large";
    case 415: return "Unsupported Media Type";
    case 422: return "Unprocessable Content";
    case 431: return "Request Header Fields Too Large";
    case 500: return "Internal Server Error";
    case 503: return "Service Unavailable";
    default: return "Status";
    }
}

void HttpConnection::readMore() {
    if (m_streaming) { m_socket->readAll(); return; }
    m_buf += m_socket->readAll();
    m_idle.start();
    while (!m_busy && !m_closing && parseOne()) {}
}

void HttpConnection::fail(int status) {
    m_keepAlive = false;
    respondJson(status, QJsonObject{{"error", QString::fromLatin1(reason(status))}});
    m_closing = true;
}

// Takes one complete request off the buffer; false when more data is needed.
bool HttpConnection::parseOne() {
    const int end = m_buf.indexOf("\r\n\r\n");
    if (end < 0) {
        if (m_buf.size() > kMaxHeader) fail(431);
        return false;
    }
    if (end > kMaxHeader) { fail(431); return false; }
    const QList<QByteArray> lines = m_buf.left(end).split('\n');
    const QList<QByteArray> start = lines.value(0).trimmed().split(' ');
    if (start.size() != 3 || !start[2].startsWith("HTTP/1.")) { fail(400); return false; }
    HttpRequest r;
    r.method = start[0].toUpper();
    const QByteArray target = start[1];
    const int q = target.indexOf('?');
    r.path = QString::fromLatin1(q < 0 ? target : target.left(q));
    if (q >= 0) r.query = QUrlQuery(QString::fromUtf8(target.mid(q + 1)));
    for (int i = 1; i < lines.size(); ++i) {
        const QByteArray line = lines[i].trimmed();
        const int colon = line.indexOf(':');
        if (colon <= 0) continue;
        r.headers.insert(line.left(colon).trimmed().toLower(), line.mid(colon + 1).trimmed());
    }
    if (r.headers.contains("transfer-encoding")) { fail(411); return false; }
    bool ok = true;
    const qint64 length = r.headers.value("content-length", "0").toLongLong(&ok);
    if (!ok || length < 0) { fail(400); return false; }
    if (length > kMaxBody) { fail(413); return false; }
    if (m_buf.size() < end + 4 + length) return false;
    r.body = m_buf.mid(end + 4, length);
    m_buf.remove(0, end + 4 + length);
    const QByteArray conn = r.header("connection").toLower();
    m_keepAlive = start[2] == "HTTP/1.1" ? conn != "close" : conn == "keep-alive";
    r.peer = m_socket->peerAddress();
    m_busy = true;
    emit request(this, r);
    return true;
}

void HttpConnection::respond(int status, const QByteArray &body, const QByteArray &contentType,
                             const QList<QPair<QByteArray, QByteArray>> &extra) {
    if (m_streaming || m_socket->state() != QAbstractSocket::ConnectedState) return;
    QByteArray head = "HTTP/1.1 " + QByteArray::number(status) + ' ' + reason(status) + "\r\n";
    if (!body.isEmpty() || status != 204) {
        head += "Content-Type: " + contentType + "\r\n";
        head += "Content-Length: " + QByteArray::number(body.size()) + "\r\n";
    }
    head += "Cache-Control: no-store\r\n";
    for (const auto &h : extra) head += h.first + ": " + h.second + "\r\n";
    head += m_keepAlive ? "Connection: keep-alive\r\n" : "Connection: close\r\n";
    head += "\r\n";
    m_socket->write(head + body);
    m_busy = false;
    if (!m_keepAlive || m_closing) {
        m_closing = true;
        m_socket->disconnectFromHost();
        return;
    }
    m_idle.start();
    // a pipelined request may already be waiting
    QMetaObject::invokeMethod(this, [this] { while (!m_busy && !m_closing && parseOne()) {} }, Qt::QueuedConnection);
}

void HttpConnection::respondJson(int status, const QJsonValue &v, const QList<QPair<QByteArray, QByteArray>> &extra) {
    const QByteArray body = v.isArray() ? QJsonDocument(v.toArray()).toJson(QJsonDocument::Compact)
                                        : QJsonDocument(v.toObject()).toJson(QJsonDocument::Compact);
    respond(status, body, "application/json", extra);
}

void HttpConnection::beginStream(const QList<QPair<QByteArray, QByteArray>> &extra) {
    QByteArray head = "HTTP/1.1 200 OK\r\nContent-Type: text/event-stream\r\nCache-Control: no-store\r\n"
                      "Connection: keep-alive\r\nX-Accel-Buffering: no\r\n";
    for (const auto &h : extra) head += h.first + ": " + h.second + "\r\n";
    m_socket->write(head + "\r\n");
    m_streaming = true;
    m_idle.stop();
}

void HttpConnection::sendEvent(const QByteArray &event, const QByteArray &data) {
    if (!m_streaming) return;
    QByteArray msg = "event: " + event + "\n";
    for (const QByteArray &line : data.split('\n')) msg += "data: " + line + "\n";
    m_socket->write(msg + "\n");
    // a client that stops reading should not make TuxRGB buffer without limit
    if (m_socket->bytesToWrite() > 4 * 1024 * 1024) m_socket->abort();
}

void HttpConnection::sendComment(const QByteArray &text) {
    if (m_streaming) m_socket->write(": " + text + "\n\n");
}

HttpServer::HttpServer(QObject *parent) : QObject(parent) {
    connect(&m_server, &QTcpServer::newConnection, this, [this] {
        while (QTcpSocket *s = m_server.nextPendingConnection()) {
            m_conns.removeAll(nullptr);
            if (m_conns.size() >= kMaxConnections) { s->abort(); s->deleteLater(); continue; }
            auto *c = new HttpConnection(s, this);
            m_conns << c;
            connect(c, &HttpConnection::request, this, &HttpServer::request);
        }
    });
}

bool HttpServer::listen(const QHostAddress &addr, quint16 port) {
    close();
    return m_server.listen(addr, port);
}

void HttpServer::close() {
    m_server.close();
    for (auto &c : m_conns)
        if (c) c->deleteLater();
    m_conns.clear();
}
