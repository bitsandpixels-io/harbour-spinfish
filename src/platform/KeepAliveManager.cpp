#include "platform/KeepAliveManager.h"

#include "app/DebugLog.h"

#include <backgroundactivity.h>

namespace ma {

KeepAliveManager::KeepAliveManager(QObject *parent)
    : QObject(parent)
    , m_activity(new BackgroundActivity())
{
}

KeepAliveManager::~KeepAliveManager()
{
    if (m_activity && (m_active || !m_activity->isStopped())) {
        m_activity->stop();
    }
    m_active = false;
}

bool KeepAliveManager::active() const
{
    return m_active;
}

void KeepAliveManager::setActive(bool active)
{
    if (m_active == active) {
        return;
    }
    m_active = active;
    // Tell Sailfish's DSME/keepalive daemon to keep the CPU from deep-sleeping
    // mid-song; release as soon as Sendspin pauses so battery life doesn't tank.
    if (m_activity) {
        if (m_active) {
            if (!m_activity->isRunning()) {
                m_activity->run();
            }
        } else {
            if (!m_activity->isStopped()) {
                m_activity->stop();
            }
        }
    }
    qCDebug(lcSpinfishApp) << "KeepAliveManager active ->" << m_active;
    emit activeChanged();
}

} // namespace ma
