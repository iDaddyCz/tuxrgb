#include "digestauth.h"
#include <QCryptographicHash>
#include <QRandomGenerator>

void DigestAuth::setCredentials(const QString &user, const QString &password) {
    if (user == m_user && password == m_password) return;
    m_user = user;
    m_password = password;
    m_nc = 0;
}

QList<QPair<QByteArray, DigestAuth::Params>> DigestAuth::parse(const QByteArray &h) {
    QList<QPair<QByteArray, Params>> out;
    const qsizetype n = h.size();
    qsizetype i = 0;
    auto skip = [&] { while (i < n && (h[i] == ' ' || h[i] == '\t' || h[i] == ',')) ++i; };
    while (true) {
        skip();
        if (i >= n) break;
        const qsizetype start = i;
        while (i < n && h[i] != ' ' && h[i] != '\t' && h[i] != '=' && h[i] != ',') ++i;
        const QByteArray token = h.mid(start, i - start).toLower();
        while (i < n && (h[i] == ' ' || h[i] == '\t')) ++i;
        if (i < n && h[i] == '=') {   // name=value of the current challenge
            ++i;
            while (i < n && (h[i] == ' ' || h[i] == '\t')) ++i;
            QByteArray value;
            if (i < n && h[i] == '"') {
                for (++i; i < n && h[i] != '"'; ++i) {
                    if (h[i] == '\\' && i + 1 < n) ++i;
                    value += h[i];
                }
                ++i;
            } else {
                const qsizetype vs = i;
                while (i < n && h[i] != ',') ++i;
                value = h.mid(vs, i - vs).trimmed();
            }
            if (out.isEmpty()) out.append({QByteArray(), {}});   // Authorization header: no scheme
            out.last().second.insert(token, value);
        } else if (!token.isEmpty()) {
            out.append({token, {}});
        }
    }
    return out;
}

bool DigestAuth::takeChallenge(const QByteArray &header) {
    const auto challenges = parse(header);
    // a device offering both gets the stronger scheme
    for (const char *scheme : {"digest", "basic"}) {
        for (const auto &c : challenges) {
            if (c.first != scheme) continue;
            const Params &p = c.second;
            if (c.first == "digest") {
                const QByteArray alg = p.value("algorithm", "MD5").toUpper();
                if (alg != "MD5" && alg != "MD5-SESS" && alg != "SHA-256" && alg != "SHA-256-SESS") continue;
                const QList<QByteArray> qops = p.value("qop").split(',');
                bool auth = false;
                for (const QByteArray &q : qops) auth |= q.trimmed().toLower() == "auth";
                if (p.contains("qop") && !auth) continue;   // auth-int only: we send no bodies to sign
                if (p.value("nonce") != m_nonce) m_nc = 0;
                m_nonce = p.value("nonce");
                m_opaque = p.value("opaque");
                m_algorithm = p.value("algorithm");
                m_qop = auth ? QByteArray("auth") : QByteArray();
                m_stale = p.value("stale").toLower() == "true";
            } else {
                m_nonce.clear();
                m_stale = false;
            }
            m_scheme = c.first;
            m_realm = p.value("realm");
            return true;
        }
    }
    return false;
}

QByteArray DigestAuth::hash(const QByteArray &algorithm, const QByteArray &data) {
    const auto alg = algorithm.toUpper().startsWith("SHA-256") ? QCryptographicHash::Sha256 : QCryptographicHash::Md5;
    return QCryptographicHash::hash(data, alg).toHex();
}

QByteArray DigestAuth::response(const QByteArray &alg, const QByteArray &user, const QByteArray &realm, const QByteArray &password,
                                 const QByteArray &method, const QByteArray &uri, const QByteArray &nonce,
                                 const QByteArray &nc, const QByteArray &cnonce, const QByteArray &qop) {
    QByteArray ha1 = hash(alg, user + ':' + realm + ':' + password);
    if (alg.toUpper().endsWith("-SESS")) ha1 = hash(alg, ha1 + ':' + nonce + ':' + cnonce);
    const QByteArray ha2 = hash(alg, method + ':' + uri);
    return qop.isEmpty() ? hash(alg, ha1 + ':' + nonce + ':' + ha2)
                         : hash(alg, ha1 + ':' + nonce + ':' + nc + ':' + cnonce + ':' + qop + ':' + ha2);
}

QByteArray DigestAuth::authorization(const QByteArray &method, const QByteArray &uri) {
    const QByteArray user = m_user.toUtf8(), pass = m_password.toUtf8();
    if (m_scheme == "basic") return "Basic " + (user + ':' + pass).toBase64();
    if (m_scheme != "digest") return {};
    const QByteArray alg = m_algorithm.isEmpty() ? QByteArray("MD5") : m_algorithm;
    const QByteArray nc = QByteArray::number(++m_nc, 16).rightJustified(8, '0');
    const QByteArray cnonce = QByteArray::number(QRandomGenerator::system()->generate64(), 16);
    const QByteArray resp = response(alg, user, m_realm, pass, method, uri, m_nonce, nc, cnonce, m_qop);
    auto quoted = [](QByteArray v) { return '"' + v.replace('\\', "\\\\").replace('"', "\\\"") + '"'; };
    QByteArray h = "Digest username=" + quoted(user) + ", realm=" + quoted(m_realm) + ", nonce=" + quoted(m_nonce)
                 + ", uri=" + quoted(uri) + ", response=" + quoted(resp);
    if (!m_algorithm.isEmpty()) h += ", algorithm=" + m_algorithm;
    if (!m_qop.isEmpty()) h += ", qop=" + m_qop + ", nc=" + nc + ", cnonce=" + quoted(cnonce);
    if (!m_opaque.isEmpty()) h += ", opaque=" + quoted(m_opaque);
    return h;
}

namespace net {
static void authAttempt(QNetworkAccessManager *nam, const QUrl &url, std::shared_ptr<DigestAuth> auth, Done done,
                        int timeoutMs, bool retried) {
    QNetworkRequest req(url);
    req.setTransferTimeout(timeoutMs);
    req.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
    QByteArray uri = url.toEncoded(QUrl::RemoveScheme | QUrl::RemoveAuthority | QUrl::RemoveFragment);
    if (uri.isEmpty()) uri = "/";
    const bool sent = auth && auth->hasCredentials() && auth->hasChallenge();
    if (sent) req.setRawHeader("Authorization", auth->authorization("GET", uri));
    const QByteArray usedNonce = auth ? auth->nonce() : QByteArray();
    QNetworkReply *r = nam->get(req);
    QObject::connect(r, &QNetworkReply::finished, r, [=] {
        r->deleteLater();
        const int status = r->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        if (status == 401 && auth && auth->takeChallenge(r->rawHeader("WWW-Authenticate")) && auth->hasCredentials() && !retried) {
            // first contact, or the nonce ran out: answer the new challenge once. A refusal of a
            // fresh answer to the same nonce means the password is wrong.
            if (!sent || auth->stale() || auth->nonce() != usedNonce) {
                authAttempt(nam, url, auth, done, timeoutMs, true);
                return;
            }
        }
        const QByteArray raw = r->readAll();
        if (done) done(r->error() == QNetworkReply::NoError, status, QJsonDocument::fromJson(raw), raw);
    });
}

void authGet(QNetworkAccessManager *nam, const QUrl &url, std::shared_ptr<DigestAuth> auth, Done done, int timeoutMs) {
    authAttempt(nam, url, std::move(auth), std::move(done), timeoutMs, false);
}
}
