#pragma once
#include <QJsonDocument>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <functional>

namespace net {
using Done = std::function<void(bool ok, int status, const QJsonDocument &doc, const QByteArray &raw)>;

// One HTTP request with a JSON body (optional) and a JSON reply. The callback runs once.
inline QNetworkReply *request(QNetworkAccessManager *nam, const QByteArray &verb, const QUrl &url,
                              const QJsonDocument &body = {}, Done done = {},
                              const QList<QPair<QByteArray, QByteArray>> &headers = {}, int timeoutMs = 4000) {
    QNetworkRequest req(url);
    req.setTransferTimeout(timeoutMs);
    req.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
    if (!body.isNull()) req.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");
    for (const auto &h : headers) req.setRawHeader(h.first, h.second);
    const QByteArray data = body.isNull() ? QByteArray() : body.toJson(QJsonDocument::Compact);
    QNetworkReply *r = verb == "GET" ? nam->get(req) : nam->sendCustomRequest(req, verb, data);
    QObject::connect(r, &QNetworkReply::finished, r, [r, done] {
        r->deleteLater();
        const int status = r->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const QByteArray raw = r->readAll();
        if (done) done(r->error() == QNetworkReply::NoError, status, QJsonDocument::fromJson(raw), raw);
    });
    return r;
}

inline QNetworkReply *get(QNetworkAccessManager *nam, const QUrl &url, Done done,
                          const QList<QPair<QByteArray, QByteArray>> &headers = {}, int timeoutMs = 4000) {
    return request(nam, "GET", url, {}, std::move(done), headers, timeoutMs);
}

// "host", "host:port", "http://host:port/path" -> URL with the given default scheme and port
inline QUrl hostUrl(const QString &address, int defaultPort = 80, const QString &scheme = "http") {
    QString a = address.trimmed();
    if (!a.contains("://")) a = scheme + "://" + a;
    QUrl u(a);
    if (u.port() < 0 && defaultPort > 0 && defaultPort != (u.scheme() == "https" ? 443 : 80)) u.setPort(defaultPort);
    return u;
}
}
