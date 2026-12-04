#pragma once
#include <QHash>
#include <QObject>
#include <QStringList>
#include <QTimer>

class HueDriver;

// Scenes saved in Hue bridges (the Hue app's room and zone scenes). Kept apart from HueDriver so
// the bridge's light and streaming code stays independent; it reads the paired bridges from the
// same config section. Each light lists the scenes it takes part in, grouped by room or zone.
class HueScenes : public QObject {
    Q_OBJECT
public:
    explicit HueScenes(HueDriver *hue);
private:
    struct Scene { QString id, name, group, room; QStringList lights; };
    struct Bridge { QString host, user; };
    QHash<QString, Bridge> bridges() const;
    void refresh();
    void assign();
    void recall(const QString &bridgeId, const QString &sceneId);
    HueDriver *m_hue;
    QHash<QString, QList<Scene>> m_scenes;   // bridge id -> scenes
    QTimer m_timer, m_assignTimer;
};
