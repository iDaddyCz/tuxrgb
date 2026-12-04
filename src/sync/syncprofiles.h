#pragma once
#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QObject>
#include <QSet>
#include <QTimer>
#include <QVariantList>

class Config;
class DeviceManager;
class SyncEngine;

// Named screen sync presets (Desktop, Game, Film): the look (brightness, saturation, smoothing,
// depth, gamma, fps) and which lights take part. The engine's settings are always the active
// profile's; moving a slider changes the active profile.
//
// A profile can list apps: while one of them runs, that profile is used and screen sync starts;
// when it quits, sync stops again (if the rule started it) and the earlier profile comes back.
// Apps are matched by process name, so "any fullscreen window" is not offered: Wayland gives
// other programs no portable way to see that.
class SyncProfiles : public QObject {
    Q_OBJECT
    Q_PROPERTY(QVariantList list READ listVariant NOTIFY listChanged)
    Q_PROPERTY(QString active READ active NOTIFY activeChanged)
    Q_PROPERTY(QString activeName READ activeName NOTIFY activeChanged)
    Q_PROPERTY(QString ruleNote READ ruleNote NOTIFY ruleChanged)
public:
    SyncProfiles(Config *config, DeviceManager *devices, SyncEngine *engine);

    QString active() const { return m_active; }
    QString activeName() const { return profile(m_active).value("name").toString(); }
    QString ruleNote() const { return m_ruleNote; }
    QJsonArray profiles() const { return m_list; }
    QJsonObject profile(const QString &id) const;
    QString find(const QString &needle) const;   // id or name, any case; empty if none
    QJsonObject toJson(const QString &id) const;  // the API's shape
    QVariantList listVariant() const;

    Q_INVOKABLE bool activate(const QString &needle);
    Q_INVOKABLE bool start(const QString &needle = {});   // switch (if given), then start sync
    Q_INVOKABLE QString create(const QString &name);       // a copy of the active profile; returns its id
    Q_INVOKABLE void remove(const QString &id);
    // fields: name, apps (list or comma-separated text), lights (light ids; empty = every light
    // that follows the screen) and any setting. Returns an error message, or empty.
    Q_INVOKABLE QString update(const QString &id, const QVariantMap &fields);
    QString update(const QString &id, const QJsonObject &fields);

signals:
    void listChanged();
    void activeChanged();
    void ruleChanged();

private:
    void apply();
    void save();
    void takeFromEngine();
    void checkRules();
    void rebuildRuleNames();
    QString uniqueId(const QString &name) const;
    int indexOf(const QString &id) const;
    bool switchTo(const QString &id, bool byRule);

    Config *m_config;
    DeviceManager *m_devices;
    SyncEngine *m_engine;
    QJsonArray m_list;
    QString m_active;
    QTimer m_rules;
    QHash<QString, QStringList> m_ruleNames;   // profile id -> process names that start it
    QSet<QString> m_running;                   // profiles whose apps ran at the last check
    QString m_ruleProfile, m_ruleReturnTo, m_ruleNote;
    bool m_ruleStarted = false;
};
