#pragma once

#include <QObject>
#include <QString>

namespace ma {

/**
 * @brief Milestone 0 platform probe verifying Qt5, Sailfish, and crypto links.
 */
class PlatformProbe : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QString summary READ summary CONSTANT)

public:
    explicit PlatformProbe(QObject *parent = nullptr);

    QString summary() const;
};

} // namespace ma
