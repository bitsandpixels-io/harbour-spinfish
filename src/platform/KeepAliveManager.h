#pragma once

#include <QObject>

#include <memory>

class BackgroundActivity;

namespace ma {

/**
 * @brief Keeps Sailfish CPU awake via libkeepalive BackgroundActivity
 *        strictly while local Sendspin audio playback is active.
 */
class KeepAliveManager : public QObject
{
    Q_OBJECT
    Q_PROPERTY(bool active READ active NOTIFY activeChanged)

public:
    explicit KeepAliveManager(QObject *parent = nullptr);
    ~KeepAliveManager() override;

    bool active() const;

    /** @brief Engages or releases libkeepalive BackgroundActivity (keep on strictly during playback). */
    void setActive(bool active);

signals:
    void activeChanged();

private:
    std::unique_ptr<BackgroundActivity> m_activity;
    bool m_active = false;
};

} // namespace ma
