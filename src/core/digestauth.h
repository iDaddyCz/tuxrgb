#pragma once
#include "net.h"
#include <QByteArray>
#include <QHash>
#include <QString>
#include <memory>

// HTTP authentication for devices that protect their local API: Digest (RFC 7616, MD5 or
// SHA-256, qop=auth) as Shelly Gen2+ uses it, and Basic as Shelly Gen1 uses it. One object per
// device: it remembers the last challenge, so later requests answer it straight away instead
// of costing a 401 round trip each.
class DigestAuth {
public:
    void setCredentials(const QString &user, const QString &password);
    bool hasCredentials() const { return !m_password.isEmpty(); }
    // Takes the WWW-Authenticate header of a 401. False if it is no scheme we can answer.
    bool takeChallenge(const QByteArray &header);
    bool hasChallenge() const { return !m_scheme.isEmpty(); }
    bool stale() const { return m_stale; }
    QByteArray nonce() const { return m_nonce; }
    void reset() { m_scheme.clear(); m_nonce.clear(); m_nc = 0; }
    // The Authorization header for one request; uri is the request target ("/rpc/X?a=1").
    QByteArray authorization(const QByteArray &method, const QByteArray &uri);

    // the "response" value of a Digest answer; qop empty for servers that predate RFC 2617
    static QByteArray response(const QByteArray &algorithm, const QByteArray &user, const QByteArray &realm, const QByteArray &password,
                               const QByteArray &method, const QByteArray &uri, const QByteArray &nonce,
                               const QByteArray &nc, const QByteArray &cnonce, const QByteArray &qop);
    // data hashed with a Digest algorithm name ("MD5", "SHA-256", with or without "-sess"), as hex
    static QByteArray hash(const QByteArray &algorithm, const QByteArray &data);
    // scheme (lower case) and name -> value pairs of each challenge in a WWW-Authenticate header,
    // or of an Authorization header
    using Params = QHash<QByteArray, QByteArray>;
    static QList<QPair<QByteArray, Params>> parse(const QByteArray &header);

private:
    QString m_user, m_password;
    QByteArray m_scheme, m_realm, m_nonce, m_opaque, m_algorithm, m_qop;
    bool m_stale = false;
    quint32 m_nc = 0;
};

namespace net {
// A GET that answers an authentication challenge: with a cached challenge the first try already
// carries credentials; a 401 is answered once (new or stale nonce). Without credentials, or when
// they are refused, done() gets status 401. Credentials are never logged.
void authGet(QNetworkAccessManager *nam, const QUrl &url, std::shared_ptr<DigestAuth> auth, Done done, int timeoutMs = 4000);
}
