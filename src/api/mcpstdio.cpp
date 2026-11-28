#include "mcpstdio.h"
#include "app/app.h"
#include "core/config.h"
#include <QCoreApplication>
#include <QDBusConnection>
#include <QDBusConnectionInterface>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QQueue>
#include <QSocketNotifier>
#include <QTcpSocket>
#include <QThread>
#include <cstdio>
#include <unistd.h>

namespace {
void writeLine(const QByteArray &line) {
    std::fwrite(line.constData(), 1, size_t(line.size()), stdout);
    std::fputc('\n', stdout);
    std::fflush(stdout);
}

void writeError(const QJsonValue &id, const QString &message) {
    writeLine(QJsonDocument(QJsonObject{{"jsonrpc", "2.0"}, {"id", id},
        {"error", QJsonObject{{"code", -32603}, {"message", message}}}}).toJson(QJsonDocument::Compact));
}

bool portOpen(int port) {
    QTcpSocket s;
    s.connectToHost(QHostAddress::LocalHost, quint16(port));
    return s.waitForConnected(300);
}
}

int runMcpStdio(int argc, char **argv) {
    QCoreApplication app(argc, argv);
    std::setvbuf(stdout, nullptr, _IOFBF, 1 << 16);

    auto settings = [] { Config c; return c.section("api"); };
    QJsonObject api = settings();
    if (!api.value("enabled").toBool(true)) {
        std::fprintf(stderr, "tuxrgb mcp: the API is switched off in TuxRGB's settings.\n");
        return 1;
    }

    // make sure TuxRGB runs (D-Bus activation starts it as its own process), then wait for its port
    auto bus = QDBusConnection::sessionBus();
    if (bus.interface() && !bus.interface()->isServiceRegistered(kDBusService).value())
        bus.interface()->startService(kDBusService);
    QElapsedTimer waited;
    waited.start();
    int port = api.value("port").toInt(8780);
    while (!portOpen(port) && waited.elapsed() < 15000) {
        QThread::msleep(300);
        api = settings();   // a first run writes the key and port only once it has started
        port = api.value("port").toInt(8780);
    }
    const QByteArray key = settings().value("key").toString().toUtf8();
    if (key.isEmpty() || !portOpen(port)) {
        std::fprintf(stderr, "tuxrgb mcp: TuxRGB is not answering on port %d.\n", port);
        return 1;
    }

    QNetworkAccessManager nam;
    QByteArray sessionId, protocol = "2025-06-18", buffer;
    QQueue<QByteArray> queue;
    bool busy = false, eof = false;
    const QUrl url(QStringLiteral("http://127.0.0.1:%1/mcp").arg(port));

    std::function<void()> next = [&] {
        if (busy) return;
        if (queue.isEmpty()) { if (eof) app.quit(); return; }
        const QByteArray line = queue.dequeue();
        const QJsonDocument doc = QJsonDocument::fromJson(line);
        const QJsonValue id = doc.isObject() ? doc.object().value("id") : QJsonValue();
        const bool expectsReply = doc.isArray() || (doc.isObject() && doc.object().contains("id"));
        if (doc.isObject() && doc.object().value("method").toString() == "initialize") {
            const QString v = doc.object().value("params").toObject().value("protocolVersion").toString();
            if (!v.isEmpty()) protocol = v.toUtf8();
        }
        QNetworkRequest req(url);
        req.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");
        req.setRawHeader("Accept", "application/json, text/event-stream");
        req.setRawHeader("Authorization", "Bearer " + key);
        req.setRawHeader("MCP-Protocol-Version", protocol);
        if (!sessionId.isEmpty()) req.setRawHeader("Mcp-Session-Id", sessionId);
        req.setTransferTimeout(30000);
        busy = true;
        QNetworkReply *r = nam.post(req, line);
        QObject::connect(r, &QNetworkReply::finished, &app, [&, r, id, expectsReply] {
            r->deleteLater();
            busy = false;
            const QByteArray sid = r->rawHeader("Mcp-Session-Id");
            if (!sid.isEmpty()) sessionId = sid;
            const QByteArray body = r->readAll().trimmed();
            const int status = r->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
            if (body.startsWith('{') || body.startsWith('['))
                writeLine(QJsonDocument::fromJson(body).toJson(QJsonDocument::Compact));
            else if (expectsReply)
                writeError(id, status ? QStringLiteral("TuxRGB answered HTTP %1").arg(status)
                                      : QStringLiteral("TuxRGB is not reachable: %1").arg(r->errorString()));
            next();
        });
    };

    auto *notifier = new QSocketNotifier(STDIN_FILENO, QSocketNotifier::Read, &app);
    QObject::connect(notifier, &QSocketNotifier::activated, &app, [&] {
        char chunk[65536];
        const ssize_t n = ::read(STDIN_FILENO, chunk, sizeof chunk);
        if (n <= 0) {
            notifier->setEnabled(false);
            eof = true;
            if (!buffer.trimmed().isEmpty()) queue.enqueue(buffer.trimmed());
            buffer.clear();
            next();
            return;
        }
        buffer.append(chunk, int(n));
        int nl;
        while ((nl = buffer.indexOf('\n')) >= 0) {
            const QByteArray line = buffer.left(nl).trimmed();
            buffer.remove(0, nl + 1);
            if (!line.isEmpty()) queue.enqueue(line);
        }
        next();
    });
    return app.exec();
}
