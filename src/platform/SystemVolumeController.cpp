#include "platform/SystemVolumeController.h"

#include <QDBusMessage>
#include <QDBusObjectPath>
#include <QDBusPendingCall>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>
#include <QDBusReply>
#include <QDBusVariant>
#include <QFileInfo>
#include <QStandardPaths>
#include <QUuid>
#include <QVariantMap>

#include <algorithm>
#include <cmath>

namespace ma {

namespace {
constexpr auto kMainVolumePath = "/com/meego/mainvolume2";
constexpr auto kMainVolumeIface = "com.Meego.MainVolume2";
constexpr auto kPulseCorePath = "/org/pulseaudio/core1";
constexpr auto kPulseCoreIface = "org.PulseAudio.Core1";
constexpr auto kPropsIface = "org.freedesktop.DBus.Properties";
constexpr auto kStepsUpdatedSignal = "StepsUpdated";
constexpr auto kStepsUpdatedFull = "com.Meego.MainVolume2.StepsUpdated";
constexpr int kEchoSuppressWindowMs = 1500;
constexpr int kMaxReconnectAttempts = 5;
} // namespace

SystemVolumeController::SystemVolumeController(QObject *parent)
    : QObject(parent)
    , m_pulseConn(QString())
    , m_connectionName(QStringLiteral("ma_pulse_mainvolume_%1")
                           .arg(QUuid::createUuid().toString().remove(QLatin1Char('{')).remove(QLatin1Char('}'))))
{
    m_reconnectTimer.setSingleShot(true);
    m_reconnectTimer.setInterval(2000);
    connect(&m_reconnectTimer, &QTimer::timeout,
            this, &SystemVolumeController::onReconnectTimer);
}

SystemVolumeController::~SystemVolumeController()
{
    m_reconnectTimer.stop();
    if (m_pulseConn.isConnected()) {
        QDBusConnection::disconnectFromPeer(m_connectionName);
    }
}

void SystemVolumeController::initialize()
{
    if (m_initialized) {
        return;
    }
    m_initialized = true;

    const QString address = resolvePulseDBusAddress();
    if (address.isEmpty() || !connectToPulsePeer(address)) {
        return;
    }

    queryInitialState();
    subscribeSignals();
}

bool SystemVolumeController::isAvailable() const
{
    return m_available;
}

int SystemVolumeController::volumePercent() const
{
    return m_volumePercent;
}

uint SystemVolumeController::stepCount() const
{
    return m_stepCount;
}

uint SystemVolumeController::currentStep() const
{
    return m_currentStep;
}

int SystemVolumeController::stepToPercent(uint step, uint stepCount)
{
    if (stepCount <= 1) {
        return 0;
    }
    const uint maxStep = stepCount - 1;
    const uint clamped = std::min(step, maxStep);
    return qBound(0,
                  static_cast<int>(std::llround(static_cast<double>(clamped) * 100.0
                                                / static_cast<double>(maxStep))),
                  100);
}

uint SystemVolumeController::percentToStep(int percent, uint stepCount)
{
    if (stepCount <= 1) {
        return 0;
    }
    const uint maxStep = stepCount - 1;
    const int clampedPct = qBound(0, percent, 100);
    const long long step = std::llround(static_cast<double>(clampedPct) * static_cast<double>(maxStep) / 100.0);
    return static_cast<uint>(std::max<long long>(0, std::min<long long>(step, static_cast<long long>(maxStep))));
}

void SystemVolumeController::setVolumePercent(int percent)
{
    const int clampedPct = qBound(0, percent, 100);
    m_volumePercent = clampedPct;

    if (!m_available || !m_pulseConn.isConnected() || m_stepCount <= 1) {
        return;
    }

    const uint targetStep = percentToStep(clampedPct, m_stepCount);
    if (targetStep == m_currentStep) {
        return;
    }

    m_pendingEchoStep = static_cast<int>(targetStep);
    m_lastWriteTimer.restart();
    m_currentStep = targetStep;

    QDBusMessage msg = QDBusMessage::createMethodCall(
        QString(),
        QString::fromLatin1(kMainVolumePath),
        QString::fromLatin1(kPropsIface),
        QStringLiteral("Set"));
    msg << QString::fromLatin1(kMainVolumeIface)
        << QStringLiteral("CurrentStep")
        << QVariant::fromValue(QDBusVariant(QVariant::fromValue<quint32>(targetStep)));

    QDBusPendingCall call = m_pulseConn.asyncCall(msg);
    auto *watcher = new QDBusPendingCallWatcher(call, this);
    connect(watcher, &QDBusPendingCallWatcher::finished, this, [this](QDBusPendingCallWatcher *w) {
        w->deleteLater();
        if (w->isError()) {
            m_pendingEchoStep = -1;
            if (!m_pulseConn.isConnected() && m_reconnectAttempts < kMaxReconnectAttempts) {
                ++m_reconnectAttempts;
                m_reconnectTimer.start();
            }
        }
    });
}

void SystemVolumeController::onStepsUpdated(uint stepCount, uint currentStep)
{
    applyStepUpdate(stepCount, currentStep, true);
}

void SystemVolumeController::onReconnectTimer()
{
    const QString address = resolvePulseDBusAddress();
    if (!address.isEmpty() && connectToPulsePeer(address)) {
        m_reconnectAttempts = 0;
        queryInitialState();
        subscribeSignals();
    } else if (m_reconnectAttempts < kMaxReconnectAttempts) {
        ++m_reconnectAttempts;
        m_reconnectTimer.start();
    }
}

QString SystemVolumeController::resolvePulseDBusAddress() const
{
    // PulseAudio exposes com.Meego.MainVolume2 over a private peer D-Bus socket
    // ($XDG_RUNTIME_DIR/pulse/dbus-socket), NOT the session bus.
    const QString runtimeDir = QStandardPaths::writableLocation(QStandardPaths::RuntimeLocation);
    if (!runtimeDir.isEmpty()) {
        const QString sockPath = runtimeDir + QStringLiteral("/pulse/dbus-socket");
        if (QFileInfo::exists(sockPath)) {
            return QStringLiteral("unix:path=%1").arg(sockPath);
        }
    }

    QDBusConnection bus = QDBusConnection::sessionBus();
    if (!bus.isConnected()) {
        return QString();
    }

    QDBusMessage call = QDBusMessage::createMethodCall(
        QStringLiteral("org.PulseAudio1"),
        QStringLiteral("/org/pulseaudio/server_lookup1"),
        QString::fromLatin1(kPropsIface),
        QStringLiteral("Get"));
    call << QStringLiteral("org.PulseAudio.ServerLookup1")
         << QStringLiteral("Address");

    const QDBusReply<QDBusVariant> reply = bus.call(call);
    if (!reply.isValid()) {
        return QString();
    }
    return reply.value().variant().toString().trimmed();
}

bool SystemVolumeController::connectToPulsePeer(const QString &address)
{
    if (m_pulseConn.isConnected()) {
        QDBusConnection::disconnectFromPeer(m_connectionName);
    }

    m_pulseConn = QDBusConnection::connectToPeer(address, m_connectionName);
    if (!m_pulseConn.isConnected()) {
        if (m_available) {
            m_available = false;
            emit availableChanged();
        }
        return false;
    }

    m_pulseConn.connect(QString(),
                        QString::fromLatin1(kMainVolumePath),
                        QString::fromLatin1(kMainVolumeIface),
                        QString::fromLatin1(kStepsUpdatedSignal),
                        this,
                        SLOT(onStepsUpdated(uint,uint)));
    return true;
}

void SystemVolumeController::queryInitialState()
{
    if (!m_pulseConn.isConnected()) {
        return;
    }

    QDBusMessage getAll = QDBusMessage::createMethodCall(
        QString(),
        QString::fromLatin1(kMainVolumePath),
        QString::fromLatin1(kPropsIface),
        QStringLiteral("GetAll"));
    getAll << QString::fromLatin1(kMainVolumeIface);

    const QDBusReply<QVariantMap> reply = m_pulseConn.call(getAll);
    if (!reply.isValid()) {
        return;
    }

    const QVariantMap props = reply.value();
    const uint sc = props.value(QStringLiteral("StepCount")).toUInt();
    const uint cs = props.value(QStringLiteral("CurrentStep")).toUInt();
    if (sc > 0) {
        applyStepUpdate(sc, cs, false);
    }
}

void SystemVolumeController::subscribeSignals()
{
    if (!m_pulseConn.isConnected()) {
        return;
    }

    // PulseAudio doesn't push signals automatically over peer D-Bus until you
    // explicitly call org.PulseAudio.Core1.ListenForSignal—forget this and volume stays silent.
    QDBusMessage listenMsg = QDBusMessage::createMethodCall(
        QString(),
        QString::fromLatin1(kPulseCorePath),
        QString::fromLatin1(kPulseCoreIface),
        QStringLiteral("ListenForSignal"));
    listenMsg << QString::fromLatin1(kStepsUpdatedFull)
              << QVariant::fromValue(QList<QDBusObjectPath>{
                     QDBusObjectPath(QString::fromLatin1(kMainVolumePath))
                 });

    QDBusPendingCall call = m_pulseConn.asyncCall(listenMsg);
    auto *watcher = new QDBusPendingCallWatcher(call, this);
    connect(watcher, &QDBusPendingCallWatcher::finished, this, [](QDBusPendingCallWatcher *w) {
        w->deleteLater();
    });
}

void SystemVolumeController::applyStepUpdate(uint stepCount, uint currentStep, bool emitSignal)
{
    if (stepCount == 0) {
        return;
    }

    const bool availChanged = !m_available;
    m_available = true;
    m_stepCount = stepCount;
    m_currentStep = std::min(currentStep, stepCount - 1);

    // Ignore PulseAudio's own echo of a step we just wrote within the last 1.5s,
    // otherwise rounding between percent <-> discrete steps can cause slider ping-pong.
    if (m_pendingEchoStep >= 0
        && static_cast<int>(m_currentStep) == m_pendingEchoStep
        && m_lastWriteTimer.isValid()
        && m_lastWriteTimer.elapsed() < kEchoSuppressWindowMs) {
        m_pendingEchoStep = -1;
        if (availChanged) {
            emit availableChanged();
        }
        return;
    }

    m_pendingEchoStep = -1;
    const int nextPercent = stepToPercent(m_currentStep, m_stepCount);
    const bool pctChanged = (nextPercent != m_volumePercent);
    m_volumePercent = nextPercent;

    if (availChanged) {
        emit availableChanged();
    }
    if (emitSignal && pctChanged) {
        emit systemVolumeChanged(m_volumePercent);
    }
}

} // namespace ma
