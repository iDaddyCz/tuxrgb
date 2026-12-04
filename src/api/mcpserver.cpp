#include "mcpserver.h"
#include "lightjson.h"
#include "core/config.h"
#include "core/devicemanager.h"
#include "sync/syncengine.h"
#include <QJsonDocument>
#include <QUuid>

namespace {
const QStringList kVersions{"2025-11-25", "2025-06-18", "2025-03-26", "2024-11-05"};

QJsonObject rpcError(const QJsonValue &id, int code, const QString &message) {
    return {{"jsonrpc", "2.0"}, {"id", id}, {"error", QJsonObject{{"code", code}, {"message", message}}}};
}

QJsonObject toolResult(const QJsonObject &structured, const QString &text = {}) {
    const QString t = text.isEmpty() ? QString::fromUtf8(QJsonDocument(structured).toJson(QJsonDocument::Compact)) : text;
    return {{"content", QJsonArray{QJsonObject{{"type", "text"}, {"text", t}}}}, {"structuredContent", structured}};
}

QJsonObject toolError(const QString &text) {
    return {{"content", QJsonArray{QJsonObject{{"type", "text"}, {"text", text}}}}, {"isError", true}};
}

QJsonObject schema(const QJsonObject &props, const QJsonArray &required = {}) {
    QJsonObject s{{"type", "object"}, {"properties", props}, {"additionalProperties", false}};
    if (!required.isEmpty()) s["required"] = required;
    return s;
}

QJsonObject annotations(const QString &title, bool readOnly, bool idempotent = true) {
    return {{"title", title}, {"readOnlyHint", readOnly}, {"destructiveHint", false}, {"idempotentHint", idempotent}, {"openWorldHint", false}};
}

const QJsonObject kLightArg{{"type", "string"},
    {"description", "Light id (e.g. \"govee/D1:2C:...\"), exact name, IP address, brand (e.g. \"hue\"), model code, part of a name, or \"all\". Use list_lights to see ids."}};
}

McpEndpoint::McpEndpoint(Config *config, DeviceManager *devices, SyncEngine *sync, QObject *parent)
    : QObject(parent), m_config(config), m_devices(devices), m_sync(sync) {}

QJsonArray McpEndpoint::tools() {
    const QJsonObject lightSchema{{"type", "object"}, {"properties", QJsonObject{
        {"id", QJsonObject{{"type", "string"}}}, {"name", QJsonObject{{"type", "string"}}},
        {"brand", QJsonObject{{"type", "string"}}}, {"brand_title", QJsonObject{{"type", "string"}}},
        {"online", QJsonObject{{"type", "boolean"}}}, {"on", QJsonObject{{"type", "boolean"}}},
        {"brightness", QJsonObject{{"type", "integer"}}}, {"color", QJsonObject{{"type", "string"}}},
        {"color_temp_kelvin", QJsonObject{{"type", "integer"}, {"description", "0 when the light shows a colour"}}},
        {"capabilities", QJsonObject{{"type", "array"}, {"items", QJsonObject{{"type", "string"}}}}}}}};
    const QJsonObject lightsOut{{"type", "object"}, {"required", QJsonArray{"lights"}}, {"properties", QJsonObject{
        {"lights", QJsonObject{{"type", "array"}, {"items", lightSchema}}},
        {"skipped", QJsonObject{{"type", "array"}, {"items", QJsonObject{{"type", "string"}}}}}}}};
    const QJsonObject syncOut{{"type", "object"}, {"properties", QJsonObject{
        {"state", QJsonObject{{"type", "string"}, {"enum", QJsonArray{"off", "starting", "running", "error"}}}},
        {"active", QJsonObject{{"type", "boolean"}}}, {"lights", QJsonObject{{"type", "array"}, {"items", QJsonObject{{"type", "string"}}}}},
        {"settings", QJsonObject{{"type", "object"}}}}}, {"required", QJsonArray{"state", "active"}}};
    const QJsonObject sceneSchema{{"type", "object"}, {"properties", QJsonObject{
        {"id", QJsonObject{{"type", "string"}}}, {"name", QJsonObject{{"type", "string"}}}, {"category", QJsonObject{{"type", "string"}}}}}};
    const QJsonObject scenesOut{{"type", "object"}, {"required", QJsonArray{"lights"}}, {"properties", QJsonObject{
        {"lights", QJsonObject{{"type", "array"}, {"items", QJsonObject{{"type", "object"}, {"properties", QJsonObject{
            {"id", QJsonObject{{"type", "string"}}}, {"name", QJsonObject{{"type", "string"}}},
            {"scenes", QJsonObject{{"type", "array"}, {"items", sceneSchema}}}}}}}}}}}};
    return {
        QJsonObject{{"name", "list_lights"}, {"title", "List lights"},
            {"description", "List the lights TuxRGB controls (all brands) with their state and what each can do."},
            {"inputSchema", schema({{"light", QJsonObject{{"type", "string"}, {"description", "Optional filter, same forms as in set_light"}}}})},
            {"outputSchema", lightsOut}, {"annotations", annotations("List lights", true)}},
        QJsonObject{{"name", "set_light"}, {"title", "Set a light"},
            {"description", "Switch, dim or colour one or more lights. Give only the fields to change. "
                            "Setting brightness, color or color_temp_kelvin also switches the light on; brightness 0 switches it off. "
                            "Lights that are following the screen can't be changed until screen sync stops. "
                            "scene starts a scene or effect from list_scenes (lights with the \"scenes\" capability)."},
            {"inputSchema", schema({{"light", kLightArg},
                {"on", QJsonObject{{"type", "boolean"}}},
                {"brightness", QJsonObject{{"type", "integer"}, {"minimum", 0}, {"maximum", 100}, {"description", "Percent"}}},
                {"color", QJsonObject{{"type", "string"}, {"description", "#RRGGBB or a CSS colour name such as \"orange\""}}},
                {"color_temp_kelvin", QJsonObject{{"type", "integer"}, {"minimum", 1000}, {"maximum", 10000}, {"description", "White temperature; can't be combined with color"}}},
                {"scene", QJsonObject{{"type", "string"}, {"description", "Scene id or exact name from list_scenes; can't be combined with color, color_temp_kelvin or segments"}}},
                {"segments", QJsonObject{{"type", "array"}, {"items", QJsonObject{{"type", "string"}}},
                    {"description", "One colour per segment, first segment first (lights with the \"segment_colors\" capability)"}}}},
                {"light"})},
            {"outputSchema", lightsOut}, {"annotations", annotations("Set a light", false)}},
        QJsonObject{{"name", "list_scenes"}, {"title", "List scenes"},
            {"description", "List the scenes and effects lights offer (stored in the light, its bridge or its cloud account). "
                            "Start one with set_light and its id or name. Hue and LIFX scenes set every light they include."},
            {"inputSchema", schema({{"light", QJsonObject{{"type", "string"}, {"description", "Optional filter, same forms as in set_light"}}}})},
            {"outputSchema", scenesOut}, {"annotations", annotations("List scenes", true)}},
        QJsonObject{{"name", "identify_light"}, {"title", "Identify a light"},
            {"description", "Show a test pattern (or blink lights without colour) for a few seconds so a person can see which light it is, then put it back."},
            {"inputSchema", schema({{"light", kLightArg}}, {"light"})}, {"annotations", annotations("Identify a light", false, false)}},
        QJsonObject{{"name", "sync_status"}, {"title", "Screen sync status"},
            {"description", "Whether screen sync (lights following the colours at the screen edges, or the music the computer plays) is running, which lights take part, and its settings."},
            {"inputSchema", schema({})}, {"outputSchema", syncOut}, {"annotations", annotations("Screen sync status", true)}},
        QJsonObject{{"name", "sync_start"}, {"title", "Start screen sync"},
            {"description", "Start screen sync. The first time, the desktop asks the person at the computer which screen to share (not when the source is music only)."},
            {"inputSchema", schema({})}, {"outputSchema", syncOut}, {"annotations", annotations("Start screen sync", false)}},
        QJsonObject{{"name", "sync_stop"}, {"title", "Stop screen sync"},
            {"description", "Stop screen sync and put every light back the way it was before."},
            {"inputSchema", schema({})}, {"outputSchema", syncOut}, {"annotations", annotations("Stop screen sync", false)}},
        QJsonObject{{"name", "set_sync_settings"}, {"title", "Change screen sync settings"},
            {"description", "Change how screen sync looks. Give only the settings to change."},
            {"inputSchema", schema({
                {"brightness", QJsonObject{{"type", "integer"}, {"minimum", 1}, {"maximum", 100}}},
                {"saturation", QJsonObject{{"type", "number"}, {"minimum", 0.5}, {"maximum", 2.5}, {"description", "Colour boost; 1 = as on screen"}}},
                {"smoothing", QJsonObject{{"type", "number"}, {"minimum", 0}, {"maximum", 0.95}, {"description", "Higher is calmer and slower"}}},
                {"depth", QJsonObject{{"type", "number"}, {"minimum", 0.02}, {"maximum", 0.5}, {"description", "How far into the screen the edges are sampled"}}},
                {"gamma", QJsonObject{{"type", "number"}, {"minimum", 0.5}, {"maximum", 2.5}}},
                {"source", QJsonObject{{"type", "string"}, {"enum", QJsonArray{"screen", "music", "both"}},
                    {"description", "What the lights follow: the screen, the music the computer plays, or the screen with brightness following the music"}}},
                {"music_mode", QJsonObject{{"type", "string"}, {"enum", QJsonArray{"spectrum", "pulse", "glow"}},
                    {"description", "With source music: spectrum = bass to treble along each light, pulse = flash a new colour on every beat, glow = one slowly changing colour that follows the loudness"}}},
                {"sensitivity", QJsonObject{{"type", "number"}, {"minimum", 0.25}, {"maximum", 3}, {"description", "How strongly the lights react to the music; 1 = normal"}}}})},
            {"outputSchema", syncOut}, {"annotations", annotations("Change screen sync settings", false)}},
    };
}

QJsonValue McpEndpoint::handle(const QJsonValue &message, QByteArray *newSessionId) {
    if (message.isArray()) {   // JSON-RPC batch (older protocol versions)
        QJsonArray out;
        for (const QJsonValue &v : message.toArray()) {
            bool note = false;
            const QJsonObject r = v.isObject() ? handleOne(v.toObject(), newSessionId, &note)
                                               : rpcError(QJsonValue::Null, -32600, "Invalid request");
            if (!note) out << r;
        }
        return out.isEmpty() ? QJsonValue(QJsonValue::Undefined) : QJsonValue(out);
    }
    if (!message.isObject()) return rpcError(QJsonValue::Null, -32700, "Parse error");
    bool note = false;
    const QJsonObject r = handleOne(message.toObject(), newSessionId, &note);
    return note ? QJsonValue(QJsonValue::Undefined) : QJsonValue(r);
}

QJsonObject McpEndpoint::handleOne(const QJsonObject &msg, QByteArray *newSessionId, bool *isNotification) {
    const QJsonValue id = msg.value("id");
    const QString method = msg.value("method").toString();
    *isNotification = !msg.contains("id");
    if (msg.value("jsonrpc").toString() != "2.0") return rpcError(id, -32600, "Invalid request");
    if (method.isEmpty()) {   // a response to something we never sent: ignore
        *isNotification = true;
        return {};
    }
    if (*isNotification) return {};   // notifications/initialized, cancelled, ...
    const QJsonObject params = msg.value("params").toObject();

    if (method == "initialize") {
        const QString asked = params.value("protocolVersion").toString();
        if (newSessionId) *newSessionId = QUuid::createUuid().toByteArray(QUuid::WithoutBraces);
        return {{"jsonrpc", "2.0"}, {"id", id}, {"result", QJsonObject{
            {"protocolVersion", kVersions.contains(asked) ? asked : kVersions.first()},
            {"capabilities", QJsonObject{{"tools", QJsonObject{{"listChanged", false}}}}},
            {"serverInfo", QJsonObject{{"name", "tuxrgb"}, {"title", "TuxRGB"}, {"version", TUXRGB_VERSION}}},
            {"instructions", "TuxRGB controls smart lights on this person's home network (Govee, Philips Hue, WLED, LIFX, WiZ, "
                             "Yeelight, Shelly, Home Assistant, OpenRGB and more) and can make them follow the screen. "
                             "Call list_lights first to see light ids; then use set_light."},
            {"_meta", QJsonObject{{"tuxrgb/instance", m_config->value("instanceId").toString()}}}}}};
    }
    if (method == "ping") return {{"jsonrpc", "2.0"}, {"id", id}, {"result", QJsonObject{}}};
    if (method == "tools/list") return {{"jsonrpc", "2.0"}, {"id", id}, {"result", QJsonObject{{"tools", tools()}}}};
    if (method == "tools/call") {
        const QString name = params.value("name").toString();
        bool known = false;
        for (const QJsonValue &t : tools()) known |= t.toObject().value("name").toString() == name;
        if (!known) return rpcError(id, -32602, QStringLiteral("Unknown tool: %1").arg(name));
        return {{"jsonrpc", "2.0"}, {"id", id}, {"result", callTool(name, params.value("arguments").toObject())}};
    }
    if (method == "resources/list") return {{"jsonrpc", "2.0"}, {"id", id}, {"result", QJsonObject{{"resources", QJsonArray{}}}}};
    if (method == "prompts/list") return {{"jsonrpc", "2.0"}, {"id", id}, {"result", QJsonObject{{"prompts", QJsonArray{}}}}};
    return rpcError(id, -32601, QStringLiteral("Method not found: %1").arg(method));
}

QJsonObject McpEndpoint::callTool(const QString &name, const QJsonObject &args) {
    auto lightsOf = [](const QList<Device *> &list) {
        QJsonArray arr;
        for (Device *d : list) arr << lightjson::light(d);
        return QJsonObject{{"lights", arr}};
    };
    const QString target = args.value("light").toString().trimmed();

    if (name == "list_lights") return toolResult(lightsOf(target.isEmpty() ? m_devices->devices() : m_devices->match(target)));

    if (name == "list_scenes") {
        QJsonArray arr;
        for (Device *d : target.isEmpty() ? m_devices->devices() : m_devices->match(target))
            if (d->canScenes()) arr << lightjson::scenes(d);
        if (arr.isEmpty())
            return toolResult(QJsonObject{{"lights", arr}}, target.isEmpty() ? "No light offers scenes." : QStringLiteral("No light matching \"%1\" offers scenes.").arg(target));
        return toolResult(QJsonObject{{"lights", arr}});
    }

    if (name == "set_light" || name == "identify_light") {
        const QList<Device *> list = m_devices->match(target);
        if (target.isEmpty() || list.isEmpty())
            return toolError(QStringLiteral("No light matches \"%1\". Call list_lights to see the lights.").arg(target));
        if (name == "identify_light") {
            for (Device *d : list) m_sync->identify(d);
            return toolResult(lightsOf(list), QStringLiteral("Identifying %1 light(s) for about 8 seconds.").arg(list.size()));
        }
        QJsonObject change = args;
        change.remove("light");
        if (change.isEmpty()) return toolError("Nothing to change: give on, brightness, color, color_temp_kelvin or scene.");
        if (const QString e = lightjson::validateChange(change); !e.isEmpty()) return toolError(e);
        QStringList problems;
        QList<Device *> done;
        for (Device *d : list) {
            const QString e = lightjson::applyChange(d, change);
            if (e.isEmpty()) done << d;
            else problems << e;
        }
        if (done.isEmpty()) return toolError(problems.join("; "));
        QJsonObject out = lightsOf(done);
        QString text = QString::fromUtf8(QJsonDocument(out).toJson(QJsonDocument::Compact));
        if (!problems.isEmpty()) {
            out["skipped"] = QJsonArray::fromStringList(problems);
            text += "\nNot changed: " + problems.join("; ");
        }
        return toolResult(out, text);
    }

    if (name == "sync_start") m_sync->start();
    else if (name == "sync_stop") m_sync->stop();
    else if (name == "set_sync_settings")
        if (const QString e = lightjson::applySyncSettings(m_sync, args); !e.isEmpty()) return toolError(e);
    return toolResult(lightjson::sync(m_sync, m_devices));
}
