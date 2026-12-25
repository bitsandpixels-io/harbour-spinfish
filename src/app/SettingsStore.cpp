#include "app/SettingsStore.h"

#include <QByteArray>
#include <QCryptographicHash>
#include <QUuid>

namespace ma {

namespace {
constexpr auto kServerUrlKey = "connection/serverUrl";
constexpr auto kLastPlayerIdKey = "players/lastPlayerId";
constexpr auto kCertGroup = "trustedCerts";
constexpr auto kClientIdKey = "sendspin/clientId";
constexpr auto kClientNameKey = "sendspin/clientName";
constexpr auto kSendspinEnabledKey = "sendspin/enabled";
constexpr auto kSendspinModeKey = "sendspin/mode";
constexpr auto kPreferredCodecKey = "sendspin/preferredCodec";
constexpr auto kAllow24BitKey = "sendspin/allow24Bit";
constexpr auto kBufferMsKey = "sendspin/bufferMs";
constexpr auto kBtSyncOffsetMsKey = "bluetooth/syncOffsetMs";
constexpr auto kAutoPauseBtKey = "bluetooth/autoPauseOnDisconnect";
constexpr auto kSignalingUrlKey = "connection/signalingUrl";
constexpr auto kJournalLoggingKey = "debug/journalLogging";
} // namespace

SettingsStore::SettingsStore(QObject *parent)
    : QObject(parent)
{
}

QString SettingsStore::serverUrl() const
{
    return m_settings.value(QString::fromLatin1(kServerUrlKey)).toString().trimmed();
}

void SettingsStore::setServerUrl(const QString &url)
{
    m_settings.setValue(QString::fromLatin1(kServerUrlKey), url.trimmed());
    m_settings.sync();
}

QString SettingsStore::lastPlayerId() const
{
    return m_settings.value(QString::fromLatin1(kLastPlayerIdKey)).toString().trimmed();
}

void SettingsStore::setLastPlayerId(const QString &playerId)
{
    m_settings.setValue(QString::fromLatin1(kLastPlayerIdKey), playerId.trimmed());
    m_settings.sync();
}

QString SettingsStore::trustedCertFingerprint(const QString &hostPort) const
{
    if (hostPort.isEmpty()) {
        return QString();
    }
    return m_settings.value(certSettingsKey(hostPort)).toString().toUpper();
}

void SettingsStore::setTrustedCertFingerprint(const QString &hostPort, const QString &sha256Fingerprint)
{
    if (hostPort.isEmpty() || sha256Fingerprint.isEmpty()) {
        return;
    }
    m_settings.setValue(certSettingsKey(hostPort), sha256Fingerprint.trimmed().toUpper());
    m_settings.sync();
}

void SettingsStore::clearTrustedCertFingerprint(const QString &hostPort)
{
    if (hostPort.isEmpty()) {
        return;
    }
    m_settings.remove(certSettingsKey(hostPort));
    m_settings.sync();
}

void SettingsStore::clearAllTrustedCerts()
{
    m_settings.beginGroup(QString::fromLatin1(kCertGroup));
    m_settings.remove(QString());
    m_settings.endGroup();
    m_settings.sync();
}

QString SettingsStore::clientId()
{
    // Generate and freeze a persistent ID once so the MA server recognizes
    // this phone as the same Sendspin player instead of spawning clones on reboot.
    QString id = m_settings.value(QString::fromLatin1(kClientIdKey)).toString().trimmed();
    if (id.isEmpty()) {
        // Qt 5.6 lacks QUuid::WithoutBraces, so strip the curly braces manually.
        id = QUuid::createUuid().toString();
        id.remove(QLatin1Char('{'));
        id.remove(QLatin1Char('}'));
        m_settings.setValue(QString::fromLatin1(kClientIdKey), id);
        m_settings.sync();
    }
    return id;
}

void SettingsStore::setClientId(const QString &clientId)
{
    const QString trimmed = clientId.trimmed();
    if (trimmed.isEmpty()) {
        return;
    }
    if (m_settings.value(QString::fromLatin1(kClientIdKey)).toString().trimmed() == trimmed) {
        return;
    }
    m_settings.setValue(QString::fromLatin1(kClientIdKey), trimmed);
    m_settings.sync();
}

QString SettingsStore::clientName() const
{
    const QString name = m_settings.value(QString::fromLatin1(kClientNameKey)).toString().trimmed();
    return name.isEmpty() ? QStringLiteral("Sailfish OS") : name;
}

void SettingsStore::setClientName(const QString &name)
{
    m_settings.setValue(QString::fromLatin1(kClientNameKey), name.trimmed());
    m_settings.sync();
}

bool SettingsStore::sendspinEnabled() const
{
    return m_settings.value(QString::fromLatin1(kSendspinEnabledKey), true).toBool();
}

void SettingsStore::setSendspinEnabled(bool enabled)
{
    m_settings.setValue(QString::fromLatin1(kSendspinEnabledKey), enabled);
    m_settings.sync();
}

QString SettingsStore::sendspinMode() const
{
    const QString mode = m_settings.value(QString::fromLatin1(kSendspinModeKey)).toString();
    return mode.isEmpty() ? QStringLiteral("proxy") : mode;
}

void SettingsStore::setSendspinMode(const QString &mode)
{
    m_settings.setValue(QString::fromLatin1(kSendspinModeKey), mode);
    m_settings.sync();
}

QString SettingsStore::preferredCodec() const
{
    const QString codec = m_settings.value(QString::fromLatin1(kPreferredCodecKey)).toString();
    return codec.isEmpty() ? QStringLiteral("auto") : codec;
}

void SettingsStore::setPreferredCodec(const QString &codec)
{
    m_settings.setValue(QString::fromLatin1(kPreferredCodecKey), codec);
    m_settings.sync();
}

bool SettingsStore::allow24BitAudio() const
{
    return m_settings.value(QString::fromLatin1(kAllow24BitKey), false).toBool();
}

void SettingsStore::setAllow24BitAudio(bool allow)
{
    m_settings.setValue(QString::fromLatin1(kAllow24BitKey), allow);
    m_settings.sync();
}

int SettingsStore::bufferMs() const
{
    return qBound(80, m_settings.value(QString::fromLatin1(kBufferMsKey), 250).toInt(), 2000);
}

void SettingsStore::setBufferMs(int ms)
{
    m_settings.setValue(QString::fromLatin1(kBufferMsKey), qBound(80, ms, 2000));
    m_settings.sync();
}

int SettingsStore::btSyncOffsetMs() const
{
    return qBound(0, m_settings.value(QString::fromLatin1(kBtSyncOffsetMsKey), 180).toInt(), 500);
}

void SettingsStore::setBtSyncOffsetMs(int ms)
{
    m_settings.setValue(QString::fromLatin1(kBtSyncOffsetMsKey), qBound(0, ms, 500));
    m_settings.sync();
}

bool SettingsStore::autoPauseOnBtDisconnect() const
{
    return m_settings.value(QString::fromLatin1(kAutoPauseBtKey), true).toBool();
}

void SettingsStore::setAutoPauseOnBtDisconnect(bool enabled)
{
    m_settings.setValue(QString::fromLatin1(kAutoPauseBtKey), enabled);
    m_settings.sync();
}

QString SettingsStore::signalingUrl() const
{
    const QString url = m_settings.value(QString::fromLatin1(kSignalingUrlKey)).toString().trimmed();
    return url.isEmpty() ? QStringLiteral("wss://signaling.music-assistant.io/ws") : url;
}

void SettingsStore::setSignalingUrl(const QString &url)
{
    m_settings.setValue(QString::fromLatin1(kSignalingUrlKey), url.trimmed());
    m_settings.sync();
}

bool SettingsStore::journalLoggingEnabled() const
{
    return m_settings.value(QString::fromLatin1(kJournalLoggingKey), false).toBool();
}

void SettingsStore::setJournalLoggingEnabled(bool enabled)
{
    m_settings.setValue(QString::fromLatin1(kJournalLoggingKey), enabled);
    m_settings.sync();
}

QString SettingsStore::certSettingsKey(const QString &hostPort) const
{
    // Hash host:port to avoid QSettings slash/colon path issues.
    const QByteArray digest = QCryptographicHash::hash(
        hostPort.toLower().toUtf8(), QCryptographicHash::Sha256).toHex();
    return QStringLiteral("%1/%2").arg(QString::fromLatin1(kCertGroup), QString::fromLatin1(digest));
}

} // namespace ma
