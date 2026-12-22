#include "app/PlatformProbe.h"

#include <QAudioDeviceInfo>
#include <QDBusConnection>
#include <QWebSocket>
#include <QtConcurrent/QtConcurrentRun>

#include <backgroundactivity.h>
#include <Secrets/secretmanager.h>
#include <openssl/evp.h>

namespace ma {

PlatformProbe::PlatformProbe(QObject *parent)
    : QObject(parent)
{
}

QString PlatformProbe::summary() const
{
    // Touch each required framework/library so the linker retains DT_NEEDED
    // entries for the Milestone 0 Harbour compliance gate.
    QWebSocket wsProbe;
    const QAudioDeviceInfo audioOut = QAudioDeviceInfo::defaultOutputDevice();
    const bool dbusReady = QDBusConnection::systemBus().isConnected();
    auto future = QtConcurrent::run([]() { return true; });
    future.waitForFinished();

    BackgroundActivity keepAlive(const_cast<PlatformProbe *>(this));
    Sailfish::Secrets::SecretManager secretManager;
    const EVP_MD *sha256 = EVP_sha256();

    return QStringLiteral(
               "Qt5WebSockets: %1\n"
               "Audio output: %2\n"
               "System D-Bus: %3\n"
               "KeepAlive state: %4\n"
               "Secrets plugin: %5\n"
               "OpenSSL EVP_sha256: %6")
        .arg(wsProbe.origin().isEmpty() ? QStringLiteral("ok") : wsProbe.origin())
        .arg(audioOut.isNull() ? QStringLiteral("default-unavailable") : audioOut.deviceName())
        .arg(dbusReady ? QStringLiteral("connected") : QStringLiteral("unavailable"))
        .arg(static_cast<int>(keepAlive.state()))
        .arg(Sailfish::Secrets::SecretManager::DefaultStoragePluginName)
        .arg(sha256 != nullptr ? QStringLiteral("ok") : QStringLiteral("missing"));
}

} // namespace ma
