// tuxrgb-selftest: checks that need no lights.
//
//   tuxrgb-selftest                                  packet layout and Digest maths (offline)
//   tuxrgb-selftest digest-live <base url> <password>  log in to a Shelly-like test server
//   tuxrgb-selftest dtls <host> <port> <identity> <key hex>  DTLS PSK handshake, then 5 HueStream packets
//
// For dtls, a local server: openssl s_server -dtls1_2 -accept 127.0.0.1:<port> -nocert
//     -psk <key hex> -psk_identity <identity> -cipher PSK-AES128-GCM-SHA256
#include "core/digestauth.h"
#include "drivers/huestream.h"
#include <QCoreApplication>
#include <QEventLoop>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QTimer>
#include <cstdio>

static int failures = 0;
static void check(bool ok, const char *what) {
    std::printf("%s  %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++failures;
}

static void offline() {
    // HueStream v2, written out byte by byte from the Entertainment API documentation
    const QByteArray area = "12345678-1234-1234-1234-123456789abc";
    const QByteArray want = QByteArray::fromHex("4875655374726561 6d"   // "HueStream"
                                                "0200"                  // version 2.0
                                                "07"                    // sequence
                                                "0000"                  // reserved
                                                "00"                    // colour space RGB
                                                "00")                   // reserved
                          + area
                          + QByteArray::fromHex("00 ffff 0000 0000"     // channel 0: red
                                                "05 1234 abcd 0101");   // channel 5
    const QByteArray got = huestream::packet(7, area, {{0, 0xffff, 0, 0}, {5, 0x1234, 0xabcd, 0x0101}});
    check(got == want, "HueStream packet matches the documented layout");
    check(got.size() == 52 + 2 * 7, "HueStream packet is 52 bytes + 7 per channel");
    QList<huestream::Channel> many;
    for (int i = 0; i < 25; ++i) many << huestream::Channel{quint8(i), 0, 0, 0};
    check(huestream::packet(0, area, many).size() == 52 + 20 * 7, "HueStream packet stops at 20 channels");

    // RFC 7616 section 3.9.1
    const QByteArray nonce = "7ypf/xlj9XXwfDPEoM4URrv/xwf94BcCAzFZH4GiTo0v", cnonce = "f2/wE4q74E6zIJEtWaHKaf5wv/H5QzzpXusqGemxURZJ";
    check(DigestAuth::response("MD5", "Mufasa", "http-auth@example.org", "Circle of Life", "GET", "/dir/index.html", nonce, "00000001", cnonce, "auth")
              == "8ca523f5e9506fed4657c9700eebdbec", "Digest MD5 answer (RFC 7616)");
    check(DigestAuth::response("SHA-256", "Mufasa", "http-auth@example.org", "Circle of Life", "GET", "/dir/index.html", nonce, "00000001", cnonce, "auth")
              == "753927fa0e85d155564e2e272a28d1802ca10daf4496794697cf8db5856cb6c1", "Digest SHA-256 answer (RFC 7616)");

    // a Shelly Gen2 challenge, and a header offering Basic before Digest
    DigestAuth a;
    a.setCredentials("admin", "secret");
    check(a.takeChallenge(R"(Digest qop="auth", realm="shellyplus1-a8032abc1234", nonce="60dc59c6", algorithm=SHA-256)"), "Shelly challenge understood");
    const QByteArray h = a.authorization("GET", "/rpc/Switch.GetStatus?id=0");
    const auto p = DigestAuth::parse(h).value(0);
    check(p.first == "digest" && p.second.value("realm") == "shellyplus1-a8032abc1234" && p.second.value("nc") == "00000001"
              && p.second.value("qop") == "auth" && p.second.value("algorithm") == "SHA-256", "Authorization header fields");
    check(p.second.value("response") == DigestAuth::response("SHA-256", "admin", "shellyplus1-a8032abc1234", "secret", "GET",
                                                             "/rpc/Switch.GetStatus?id=0", "60dc59c6", "00000001", p.second.value("cnonce"), "auth"),
          "Authorization header answer");
    check(DigestAuth::parse(a.authorization("GET", "/")).value(0).second.value("nc") == "00000002", "nonce count goes up");
    DigestAuth b;
    b.setCredentials("admin", "pw");
    check(b.takeChallenge(R"(Basic realm="x", Digest realm="dev", nonce="abc", qop="auth,auth-int", algorithm=MD5)")
              && DigestAuth::parse(b.authorization("GET", "/")).value(0).first == "digest", "Digest preferred over Basic");
    DigestAuth c;
    c.setCredentials("admin", "pw");
    check(c.takeChallenge(R"(Basic realm="shelly1-123")") && c.authorization("GET", "/") == "Basic " + QByteArray("admin:pw").toBase64(), "Basic answer");
}

static void digestLive(const QUrl &base, const QString &password) {
    QNetworkAccessManager nam;
    const QUrl url = base.resolved(QUrl("/rpc/Shelly.GetStatus"));
    auto run = [&](std::shared_ptr<DigestAuth> auth, const QUrl &u = {}) {
        int status = 0;
        QJsonObject obj;
        QEventLoop loop;
        net::authGet(&nam, u.isEmpty() ? url : u, auth, [&](bool, int st, const QJsonDocument &doc, const QByteArray &) {
            status = st;
            obj = doc.object();
            loop.quit();
        });
        loop.exec();
        return qMakePair(status, obj);
    };
    auto stats = [&] { return run(nullptr, base.resolved(QUrl("/stats"))).second; };
    auto fresh = [](const QString &pw) { auto a = std::make_shared<DigestAuth>(); a->setCredentials("admin", pw); return a; };

    check(run(fresh({})).first == 401, "no password: 401");
    check(run(fresh(password + "x")).first == 401, "wrong password: 401");
    auto auth = fresh(password);
    const auto ok = run(auth);
    check(ok.first == 200 && ok.second.contains("switch:0"), "right password: 200 with the status");
    const int before = stats().value("requests").toInt();
    check(run(auth).first == 200 && stats().value("requests").toInt() == before + 1, "next request answers the cached challenge (1 request)");
    run(nullptr, base.resolved(QUrl("/expire")));   // the server forgets its nonces
    const int beforeStale = stats().value("requests").toInt();
    check(run(auth).first == 200 && stats().value("requests").toInt() == beforeStale + 2, "stale nonce: one retry, then 200");
    check(stats().value("bad_nc").toInt() == 0, "server saw no reused nonce count");
    check(run(fresh(password), base.resolved(QUrl("/basic/rpc/Shelly.GetStatus"))).first == 200, "Basic login (Gen1 style): 200");
    check(run(fresh("nope"), base.resolved(QUrl("/basic/rpc/Shelly.GetStatus"))).first == 401, "Basic wrong password: 401");
}

static void dtls(const QString &host, quint16 port, const QByteArray &identity, const QByteArray &keyHex) {
    DtlsPskLink link;
    QEventLoop loop;
    bool opened = false;
    QString error;
    QObject::connect(&link, &DtlsPskLink::opened, &loop, [&] { opened = true; loop.quit(); });
    QObject::connect(&link, &DtlsPskLink::failed, &loop, [&](const QString &why) { error = why; loop.quit(); });
    QTimer::singleShot(8000, &loop, &QEventLoop::quit);
    link.open(QHostAddress(host), port, identity, QByteArray::fromHex(keyHex));
    if (error.isEmpty() && !opened) loop.exec();
    check(opened, qPrintable("DTLS 1.2 PSK handshake " + (error.isEmpty() ? QString() : "(" + error + ")")));
    if (!opened) return;
    int sent = 0;
    for (quint8 i = 0; i < 5; ++i) {
        sent += link.send(huestream::packet(i, "12345678-1234-1234-1234-123456789abc", {{0, 0xffff, 0x8000, 0}}));
        QEventLoop wait;
        QTimer::singleShot(100, &wait, &QEventLoop::quit);
        wait.exec();
    }
    check(sent == 5, "5 HueStream packets sent encrypted");
    link.close();
}

int main(int argc, char **argv) {
    QCoreApplication app(argc, argv);
    const QStringList a = app.arguments();
    if (a.value(1) == "digest-live" && a.size() >= 4) digestLive(QUrl(a[2]), a[3]);
    else if (a.value(1) == "dtls" && a.size() >= 6) dtls(a[2], quint16(a[3].toUInt()), a[4].toUtf8(), a[5].toLatin1());
    else if (a.size() == 1) offline();
    else { std::fprintf(stderr, "usage: see the top of tests/selftest.cpp\n"); return 2; }
    std::printf(failures ? "%d check(s) failed\n" : "all checks passed\n", failures);
    return failures ? 1 : 0;
}
