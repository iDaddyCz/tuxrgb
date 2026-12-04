#pragma once
#include "httpserver.h"
#include "mcpserver.h"
#include <QHash>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QObject>
#include <QSet>
#include <QTimer>

class Config;
class Device;
class DeviceManager;
class SyncEngine;

// The HTTP API: REST under /api/v1, server-sent events, MCP at /mcp, and outgoing webhooks.
// Every request needs the key (Authorization: Bearer <key> or X-API-Key).
class ApiServer : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool enabled READ enabled WRITE setEnabled NOTIFY changed)
    Q_PROPERTY(bool lanAccess READ lanAccess WRITE setLanAccess NOTIFY changed)
    Q_PROPERTY(int port READ port WRITE setPort NOTIFY changed)
    Q_PROPERTY(QString key READ key NOTIFY changed)
    Q_PROPERTY(QString status READ status NOTIFY changed)
    Q_PROPERTY(bool listening READ listening NOTIFY changed)
    Q_PROPERTY(QString localUrl READ localUrl NOTIFY changed)
    Q_PROPERTY(QString lanUrl READ lanUrl NOTIFY changed)
    Q_PROPERTY(QVariantList webhooks READ webhooksVariant NOTIFY webhooksChanged)
public:
    ApiServer(Config *config, DeviceManager *devices, SyncEngine *sync, QObject *parent = nullptr);
    void start();

    bool enabled() const;
    void setEnabled(bool v);
    bool lanAccess() const;
    void setLanAccess(bool v);
    int port() const;
    void setPort(int p);
    QString key() const;
    QString status() const { return m_status; }
    bool listening() const { return m_http.isListening(); }
    QString localUrl() const;
    QString lanUrl() const;
    QVariantList webhooksVariant() const;

    Q_INVOKABLE QString newKey();
    Q_INVOKABLE void addWebhook(const QString &url, const QString &events);   // events: comma-separated, empty = all
    Q_INVOKABLE void removeWebhook(int index);
    Q_INVOKABLE void testWebhook(int index);
    Q_INVOKABLE QString webhookSecret(int index) const;

    static QStringList eventNames();
    static QString lanAddress();

signals:
    void changed();
    void webhooksChanged();

private:
    void restart();
    void onRequest(HttpConnection *c, const HttpRequest &r);
    bool authorized(const HttpRequest &r) const;
    void routeLights(HttpConnection *c, const HttpRequest &r, const QString &rest);
    void routeSync(HttpConnection *c, const HttpRequest &r, const QString &rest);
    void routeGroups(HttpConnection *c, const HttpRequest &r, const QString &rest);
    void routeProfiles(HttpConnection *c, const HttpRequest &r, const QString &rest);
    void routeMcp(HttpConnection *c, const HttpRequest &r);
    void emitEvent(const QString &event, const QJsonObject &data);
    void deliver(int index, const QString &event, const QByteArray &body, int attempt);
    void lightChanged(Device *d);
    QJsonObject api() const;
    QList<QPair<QByteArray, QByteArray>> cors(const HttpRequest &r) const;

    Config *m_config;
    DeviceManager *m_devices;
    SyncEngine *m_sync;
    HttpServer m_http;
    McpEndpoint m_mcp;
    QNetworkAccessManager m_nam;
    QList<QPointer<HttpConnection>> m_streams;
    QSet<Device *> m_dirty;
    QSet<QString> m_dirtyGroups;   // group ids
    QHash<QString, QByteArray> m_lastState;   // light id -> last JSON sent as an event
    QTimer m_flush, m_keepAlive, m_syncSettingsTimer;
    QString m_status;
    QHash<int, QString> m_hookStatus;   // index -> last delivery result
    QHash<int, int> m_inFlight;
};
