#pragma once

#include <QCryptographicHash>
#include <QCoreApplication>
#include <QSslCertificate>
#include <QSslError>
#include <QString>
#include <QStringList>
#include <QUrl>

namespace ma {
/** @brief Helpers for host:port keying and SHA-256 TLS certificate presentation. */
namespace TlsUtils {

/** @brief Canonical lowercase "host:port" key for QSettings certificate pinning. */
inline QString hostPortKey(const QUrl &url)
{
    const QString host = url.host().toLower();
    if (host.isEmpty()) {
        return QString();
    }
    int port = url.port(-1);
    if (port <= 0) {
        const QString scheme = url.scheme().toLower();
        port = (scheme == QLatin1String("https") || scheme == QLatin1String("wss")) ? 443 : 80;
    }
    return QStringLiteral("%1:%2").arg(host).arg(port);
}

inline QString sha256Fingerprint(const QSslCertificate &cert)
{
    if (cert.isNull()) {
        return QString();
    }
    const QByteArray hex = cert.digest(QCryptographicHash::Sha256).toHex().toUpper();
    QStringList pairs;
    pairs.reserve(hex.size() / 2);
    for (int i = 0; i + 1 < hex.size(); i += 2) {
        pairs.append(QString::fromLatin1(hex.mid(i, 2)));
    }
    return pairs.join(QLatin1Char(':'));
}

inline QSslCertificate extractPeerCertificate(const QList<QSslError> &errors,
                                              const QSslCertificate &fallbackCert)
{
    for (const QSslError &err : errors) {
        if (!err.certificate().isNull()) {
            return err.certificate();
        }
    }
    return fallbackCert;
}

inline QString formatCertSubject(const QSslCertificate &cert)
{
    if (cert.isNull()) {
        return QCoreApplication::translate("ma::TlsUtils", "Unknown Certificate");
    }
    const QString cn = cert.subjectInfo(QSslCertificate::CommonName).join(QStringLiteral(", "));
    const QString org = cert.subjectInfo(QSslCertificate::Organization).join(QStringLiteral(", "));
    if (!cn.isEmpty() && !org.isEmpty()) {
        return QStringLiteral("%1 (%2)").arg(cn, org);
    }
    return !cn.isEmpty()
               ? cn
               : (!org.isEmpty()
                      ? org
                      : QCoreApplication::translate("ma::TlsUtils", "Self-signed / Unknown CN"));
}

inline QString summarizeSslErrors(const QList<QSslError> &errors)
{
    QStringList lines;
    for (const QSslError &err : errors) {
        if (!err.errorString().isEmpty() && !lines.contains(err.errorString())) {
            lines.append(err.errorString());
        }
    }
    return lines.join(QStringLiteral("; "));
}

} // namespace TlsUtils
} // namespace ma
