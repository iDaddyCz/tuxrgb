#pragma once
#include <QJsonObject>
#include <QObject>
#include <QTimer>

// JSON settings in ~/.config/tuxrgb/config.json, written with a short debounce.
class Config : public QObject {
    Q_OBJECT
public:
    explicit Config(QObject *parent = nullptr);
    QJsonObject section(const QString &name) const { return m_root.value(name).toObject(); }
    void setSection(const QString &name, const QJsonObject &obj);
    QJsonValue value(const QString &key, const QJsonValue &def = {}) const;
    void setValue(const QString &key, const QJsonValue &v);
    void saveNow();
    static QString path();
private:
    QJsonObject m_root;
    QTimer m_timer;
};
