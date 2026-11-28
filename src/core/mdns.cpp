#include "mdns.h"
#include <QDBusArgument>
#include <QDBusConnection>
#include <QDBusConnectionInterface>
#include <QDBusObjectPath>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>

namespace {
const QString kAvahi = QStringLiteral("org.freedesktop.Avahi");
}

Mdns *Mdns::instance() {
    static Mdns *m = new Mdns;
    return m;
}

Mdns::Mdns(QObject *parent) : QObject(parent) {
    auto bus = QDBusConnection::systemBus();
    m_available = bus.isConnected() && bus.interface() && bus.interface()->isServiceRegistered(kAvahi).value();
    if (!m_available) return;
    // subscribe before creating browsers: Avahi may announce items before ServiceBrowserNew returns
    bus.connect(kAvahi, QString(), "org.freedesktop.Avahi.ServiceBrowser", "ItemNew", this, SLOT(onItemNew(QDBusMessage)));
}

void Mdns::browse(const QString &type) {
    if (!m_available || m_browsing.contains(type)) return;
    m_browsing.insert(type);
    QDBusMessage msg = QDBusMessage::createMethodCall(kAvahi, "/", "org.freedesktop.Avahi.Server", "ServiceBrowserNew");
    msg << int(-1) << int(0) << type << QString("local") << uint(0);   // any interface, IPv4
    QDBusConnection::systemBus().asyncCall(msg);
}

void Mdns::onItemNew(const QDBusMessage &msg) {
    const auto a = msg.arguments();
    if (a.size() < 5) return;
    const QString type = a[3].toString();
    if (!m_browsing.contains(type)) return;
    resolve(a[0].toInt(), a[1].toInt(), a[2].toString(), type, a[4].toString());
}

void Mdns::resolve(int iface, int proto, const QString &name, const QString &type, const QString &domain) {
    QDBusMessage msg = QDBusMessage::createMethodCall(kAvahi, "/", "org.freedesktop.Avahi.Server", "ResolveService");
    msg << iface << proto << name << type << domain << int(0) << uint(0);
    auto *w = new QDBusPendingCallWatcher(QDBusConnection::systemBus().asyncCall(msg), this);
    connect(w, &QDBusPendingCallWatcher::finished, this, [this, type](QDBusPendingCallWatcher *w) {
        w->deleteLater();
        const QDBusMessage reply = w->reply();
        const auto r = reply.arguments();
        if (reply.type() != QDBusMessage::ReplyMessage || r.size() < 10) return;
        QStringList txt;
        const auto arg = r[9].value<QDBusArgument>();
        arg.beginArray();
        while (!arg.atEnd()) {
            QByteArray item;
            arg >> item;
            txt << QString::fromUtf8(item);
        }
        arg.endArray();
        emit found(type, r[2].toString(), r[7].toString(), int(r[8].toUInt()), txt);
    });
}
