#pragma once
#include <QDBusMessage>
#include <QHash>
#include <QObject>
#include <QSet>

// mDNS service discovery through the Avahi daemon over D-Bus (present on nearly every
// desktop distribution). Without Avahi it finds nothing and stays silent.
class Mdns : public QObject {
    Q_OBJECT
public:
    static Mdns *instance();
    void browse(const QString &type);   // e.g. "_wled._tcp"; safe to call repeatedly

signals:
    // txt: key=value strings from the TXT record
    void found(const QString &type, const QString &name, const QString &address, int port, const QStringList &txt);

private slots:
    void onItemNew(const QDBusMessage &msg);

private:
    explicit Mdns(QObject *parent = nullptr);
    void resolve(int iface, int proto, const QString &name, const QString &type, const QString &domain);
    QSet<QString> m_browsing;
    bool m_available = false;
};
