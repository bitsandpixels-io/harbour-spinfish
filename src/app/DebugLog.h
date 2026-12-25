#pragma once

#include <QLoggingCategory>
#include <QString>
#include <QStringList>

namespace ma {

Q_DECLARE_LOGGING_CATEGORY(lcSpinfishApp)
Q_DECLARE_LOGGING_CATEGORY(lcSpinfishSecrets)
Q_DECLARE_LOGGING_CATEGORY(lcSpinfishTransport)
Q_DECLARE_LOGGING_CATEGORY(lcSpinfishWebRtc)
Q_DECLARE_LOGGING_CATEGORY(lcSpinfishMa)
Q_DECLARE_LOGGING_CATEGORY(lcSpinfishSendspin)
Q_DECLARE_LOGGING_CATEGORY(lcSpinfishAudio)

/**
 * @brief Live journal logging controller and bounded in-memory log ring buffer.
 *
 * Bridges Sailfish systemd-journald output (via Qt's message handler -> stderr)
 * with a runtime-toggleable QLoggingCategory filter so verbose debug logging
 * across all Spinfish subsystems can be turned on/off live without restarting.
 */
class DebugLog
{
public:
    static constexpr int kMaxBufferedLines = 250;

    /** @brief Installs the category filter and message handler (idempotent). */
    static void install();

    /** @brief Enables or disables verbose debug logging for all spinfish.* categories live. */
    static void setJournalLoggingEnabled(bool enabled);
    static bool isJournalLoggingEnabled();

    /** @brief Returns up to @p maxLines most recent captured log lines. */
    static QStringList recentLogLines(int maxLines = 150);
    static QString recentLogsText(int maxLines = 150);
    static void clearRecentLogs();
};

} // namespace ma
