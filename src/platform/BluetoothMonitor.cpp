#include "platform/BluetoothMonitor.h"

#include "app/SettingsStore.h"
#include "sendspin/SendspinPlayer.h"

namespace ma {

BluetoothMonitor::BluetoothMonitor(SettingsStore *settings,
                                   SendspinPlayer *sendspin,
                                   QObject *parent)
    : QObject(parent)
    , m_settings(settings)
    , m_sendspin(sendspin)
{
}

BluetoothMonitor::~BluetoothMonitor() = default;

bool BluetoothMonitor::available() const { return m_available; }
QString BluetoothMonitor::address() const { return m_address; }
QString BluetoothMonitor::iconName() const { return m_iconName; }
bool BluetoothMonitor::audioPlaying() const { return m_audioPlaying; }

int BluetoothMonitor::syncOffsetMs() const
{
    return m_settings ? m_settings->btSyncOffsetMs() : 180;
}

bool BluetoothMonitor::autoPauseOnDisconnect() const
{
    return m_settings ? m_settings->autoPauseOnBtDisconnect() : true;
}

void BluetoothMonitor::setSyncOffsetMs(int ms)
{
    if (m_settings) {
        m_settings->setBtSyncOffsetMs(ms);
    }
    applyOffsetToPlayer();
    emit syncOffsetChanged();
}

void BluetoothMonitor::setAutoPauseOnDisconnect(bool enabled)
{
    if (m_settings) {
        m_settings->setAutoPauseOnBtDisconnect(enabled);
    }
    emit autoPauseChanged();
}

void BluetoothMonitor::updateDeviceState(bool available,
                                         const QString &address,
                                         const QString &iconName,
                                         bool audioPlaying)
{
    const bool wasAvailable = m_available;
    const QString prevAddress = m_address;
    if (m_available == available
        && m_address == address
        && m_iconName == iconName
        && m_audioPlaying == audioPlaying) {
        return;
    }

    m_available = available;
    m_address = address;
    m_iconName = iconName;
    m_audioPlaying = audioPlaying;
    if (m_available) {
        m_disconnectHandled = false;
    }
    emit stateChanged();

    if (m_available != wasAvailable || m_address != prevAddress) {
        applyOffsetToPlayer();
    }

    if (wasAvailable && !m_available) {
        handleAudioStreamDisconnected();
    }
}

void BluetoothMonitor::handleAudioStreamDisconnected()
{
    if (m_sendspin) {
        m_sendspin->setBluetoothAudioActive(false, 0);
    }
    // Sailfish.Bluetooth can fire audioStreamDisconnected AND drop available->false
    // back-to-back; guard with m_disconnectHandled so we only auto-pause once
    // (don't want a stray play/pause toggle waking the phone speaker on the train).
    if (m_disconnectHandled) {
        return;
    }
    m_disconnectHandled = true;
    if (autoPauseOnDisconnect() && (!m_sendspin || m_sendspin->enabled())) {
        emit autoPauseRequested();
    }
}

void BluetoothMonitor::applyOffsetToPlayer()
{
    if (!m_sendspin) {
        return;
    }
    const bool active = m_available && !m_address.isEmpty();
    m_sendspin->setBluetoothAudioActive(active, active ? syncOffsetMs() : 0);
}

} // namespace ma
