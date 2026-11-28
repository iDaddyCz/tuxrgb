#pragma once
#include "core/devicemanager.h"
#include <QPointer>

class McpDriver;
class McpServer;

// A light that another MCP server exposes (another TuxRGB, or Home Assistant's MCP server).
class McpDevice : public Device {
    Q_OBJECT
public:
    McpDevice(McpDriver *drv, const QString &uid);
    QPointer<McpServer> server;
    QString remoteId;        // the light's id or name on that server
    void refresh() override {}
    void poll() override {}
    void restore(const Snapshot &s) override;
protected:
    void sendPower(bool on) override;
    void sendBrightness(int v) override;
    void sendColor(const QColor &c) override;
    void sendColorTemp(int k) override;
    void saveExtra(QJsonObject &o) const override { o["remote"] = remoteId; }
    void loadExtra(const QJsonObject &o) override { remoteId = o.value("remote").toString(); }
};

// One MCP server connection (Streamable HTTP transport).
class McpServer : public QObject {
    Q_OBJECT
public:
    McpServer(McpDriver *drv, const QString &name, const QString &url, const QString &token);
    QString name, url, token, profile, status, sessionId;
    QStringList tools;
    void connectNow();
    void poll();
    void callTool(const QString &tool, const QJsonObject &args, std::function<void(bool ok, const QJsonObject &result)> done = {});
    void setLight(McpDevice *d, const QJsonObject &change);
private:
    void rpc(const QString &method, const QJsonObject &params, std::function<void(bool ok, const QJsonObject &result, const QString &error)> done);
    void notify(const QString &method);
    void setStatus(const QString &s);
    void applyTuxRgb(const QJsonObject &result);
    void applyHomeAssistant(const QString &text);
    McpDriver *m_drv;
    int m_nextId = 1;
    bool m_ready = false, m_polling = false;
};

class McpDriver : public Driver {
    Q_OBJECT
    Q_PROPERTY(QVariantList servers READ serversVariant NOTIFY serversChanged)
public:
    explicit McpDriver(DeviceManager *mgr);
    QString brand() const override { return "mcp"; }
    QString title() const override { return "MCP server"; }
    void start() override;
    void poll() override;
    Device *restoreDevice(const QString &uid, const QJsonObject &saved) override;
    QVariantList serversVariant() const;
    Q_INVOKABLE void addServer(const QString &name, const QString &url, const QString &token);
    Q_INVOKABLE void removeServer(const QString &name);
    QString instanceId() const;                 // to refuse connecting TuxRGB to itself
    McpDevice *ensureDevice(McpServer *s, const QString &remoteId);
    QNetworkAccessManager *http() { return nam(); }
    void serverChanged() { emit serversChanged(); }
signals:
    void serversChanged();
private:
    void save();
    QList<McpServer *> m_servers;
};
