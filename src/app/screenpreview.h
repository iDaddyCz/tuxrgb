#pragma once
#include "sync/syncengine.h"
#include <QPainter>
#include <QQuickPaintedItem>

// Paints the reduced screen picture the sync engine is working from.
class ScreenPreview : public QQuickPaintedItem {
    Q_OBJECT
    Q_PROPERTY(QObject *engine READ engine WRITE setEngine NOTIFY engineChanged)
public:
    using QQuickPaintedItem::QQuickPaintedItem;
    QObject *engine() const { return m_engine; }
    void setEngine(QObject *e) {
        auto *s = qobject_cast<SyncEngine *>(e);
        if (s == m_engine) return;
        if (m_engine) m_engine->disconnect(this);
        m_engine = s;
        if (s) connect(s, &SyncEngine::previewChanged, this, [this] { update(); });
        emit engineChanged();
        update();
    }
    void paint(QPainter *p) override {
        const QImage img = m_engine ? m_engine->previewImage() : QImage();
        if (img.isNull()) return;
        p->setRenderHint(QPainter::SmoothPixmapTransform);
        p->drawImage(boundingRect(), img);
    }
signals:
    void engineChanged();
private:
    SyncEngine *m_engine = nullptr;
};
