#pragma once
#include <QJsonArray>
#include <QJsonObject>
#include <QObject>

class Config;
class DeviceManager;
class SyncEngine;

// TuxRGB as an MCP server: JSON-RPC messages in, results out. The transport (HTTP POST /mcp,
// or `tuxrgb mcp` over stdio, which forwards to it) is outside this class.
class McpEndpoint : public QObject {
    Q_OBJECT
public:
    McpEndpoint(Config *config, DeviceManager *devices, SyncEngine *sync, QObject *parent = nullptr);
    // Returns the response(s); an undefined value means nothing to send (notifications only).
    QJsonValue handle(const QJsonValue &message, QByteArray *newSessionId);
    static QJsonArray tools();
private:
    QJsonObject handleOne(const QJsonObject &msg, QByteArray *newSessionId, bool *isNotification);
    QJsonObject callTool(const QString &name, const QJsonObject &args);
    Config *m_config;
    DeviceManager *m_devices;
    SyncEngine *m_sync;
};
