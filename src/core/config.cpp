#include "config.h"
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QSaveFile>
#include <QStandardPaths>

QString Config::path() {
    return QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation) + "/tuxrgb/config.json";
}

Config::Config(QObject *parent) : QObject(parent) {
    QFile f(path());
    if (f.open(QIODevice::ReadOnly))
        m_root = QJsonDocument::fromJson(f.readAll()).object();
    m_timer.setSingleShot(true);
    m_timer.setInterval(400);
    connect(&m_timer, &QTimer::timeout, this, &Config::saveNow);
}

void Config::setSection(const QString &name, const QJsonObject &obj) {
    if (m_root.value(name).toObject() == obj) return;
    m_root[name] = obj;
    m_timer.start();
}

QJsonValue Config::value(const QString &key, const QJsonValue &def) const {
    return m_root.contains(key) ? m_root.value(key) : def;
}

void Config::setValue(const QString &key, const QJsonValue &v) {
    if (m_root.value(key) == v) return;
    m_root[key] = v;
    m_timer.start();
}

void Config::saveNow() {
    m_timer.stop();
    QDir().mkpath(QFileInfo(path()).absolutePath());
    QSaveFile f(path());
    if (!f.open(QIODevice::WriteOnly)) return;
    // holds access keys and tokens, so only the owner may read it
    f.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner);
    f.write(QJsonDocument(m_root).toJson());
    f.commit();
}
