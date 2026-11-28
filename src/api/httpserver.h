#pragma once
#include <QHash>
#include <QHostAddress>
#include <QObject>
#include <QPointer>
#include <QTcpServer>
#include <QTimer>
#include <QUrlQuery>

class QTcpSocket;

struct HttpRequest {
    QByteArray method;
    QString path;            // percent-decoding left to the router (light ids contain '/')
    QUrlQuery query;
    QHash<QByteArray, QByteArray> headers;   // names in lower case
    QByteArray body;
    QHostAddress peer;
    QByteArray header(const QByteArray &name) const { return headers.value(name.toLower()); }
};

// One client connection. Requests on it are answered in order (HTTP/1.1 keep-alive).
class HttpConnection : public QObject {
    Q_OBJECT
public:
    explicit HttpConnection(QTcpSocket *socket, QObject *parent);
    void respond(int status, const QByteArray &body, const QByteArray &contentType = "application/json",
                 const QList<QPair<QByteArray, QByteArray>> &extra = {});
    void respondJson(int status, const QJsonValue &v, const QList<QPair<QByteArray, QByteArray>> &extra = {});
    // Server-sent events: after this the connection only carries events until it closes.
    void beginStream(const QList<QPair<QByteArray, QByteArray>> &extra = {});
    void sendEvent(const QByteArray &event, const QByteArray &data);
    void sendComment(const QByteArray &text);
    bool streaming() const { return m_streaming; }
    QHostAddress peer() const;
    static QByteArray reason(int status);

signals:
    void request(HttpConnection *c, const HttpRequest &r);
    void closed(HttpConnection *c);

private:
    void readMore();
    bool parseOne();
    void fail(int status);
    QTcpSocket *m_socket;
    QByteArray m_buf;
    QTimer m_idle;
    bool m_busy = false, m_keepAlive = true, m_streaming = false, m_closing = false;
};

class HttpServer : public QObject {
    Q_OBJECT
public:
    explicit HttpServer(QObject *parent = nullptr);
    bool listen(const QHostAddress &addr, quint16 port);
    void close();
    bool isListening() const { return m_server.isListening(); }
    QString errorString() const { return m_server.errorString(); }
signals:
    void request(HttpConnection *c, const HttpRequest &r);
private:
    QTcpServer m_server;
    QList<QPointer<HttpConnection>> m_conns;
};
