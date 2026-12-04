#pragma once
#include <QJsonObject>
#include <QList>

class Device;
class DeviceManager;
class LightGroup;
class SyncEngine;

// The JSON shape of lights and screen sync shared by the HTTP API, events, webhooks and MCP.
namespace lightjson {
QJsonObject light(Device *d);
QJsonObject sync(SyncEngine *s, DeviceManager *mgr);
QJsonObject scenes(Device *d);   // {id, name, scenes: [{id, name, category}]}
QJsonObject group(LightGroup *g);
// A light change for every member of a group: the changed lights, plus "skipped" for the rest.
QJsonObject applyGroupChange(LightGroup *g, const QJsonObject &change);
// Applies {on, brightness, color, color_temp_kelvin, scene, segments}. Returns an error message, or empty on success.
QString applyChange(Device *d, const QJsonObject &change);
QString validateChange(const QJsonObject &change);
QString applySyncSettings(SyncEngine *s, const QJsonObject &settings);
}
