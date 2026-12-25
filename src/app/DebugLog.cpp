#include "app/DebugLog.h"

#include <QDateTime>
#include <QMutex>
#include <QMutexLocker>

#include <atomic>
#include <cstdio>
#include <cstring>
#include <deque>

namespace ma {

Q_LOGGING_CATEGORY(lcSpinfishApp, "spinfish.app")
Q_LOGGING_CATEGORY(lcSpinfishSecrets, "spinfish.secrets")
Q_LOGGING_CATEGORY(lcSpinfishTransport, "spinfish.transport")
Q_LOGGING_CATEGORY(lcSpinfishWebRtc, "spinfish.webrtc")
Q_LOGGING_CATEGORY(lcSpinfishMa, "spinfish.ma")
Q_LOGGING_CATEGORY(lcSpinfishSendspin, "spinfish.sendspin")
Q_LOGGING_CATEGORY(lcSpinfishAudio, "spinfish.audio")

namespace {

std::atomic<bool> g_installed{false};
std::atomic<bool> g_journalEnabled{false};
std::atomic<bool> g_useFilterB{false};
QLoggingCategory::CategoryFilter g_prevCategoryFilter = nullptr;
QtMessageHandler g_prevMessageHandler = nullptr;

QMutex g_logMutex;
std::deque<QString> g_logRing;

char levelTag(QtMsgType type)
{
    switch (type) {
    case QtDebugMsg:
        return 'D';
    case QtInfoMsg:
        return 'I';
    case QtWarningMsg:
        return 'W';
    case QtCriticalMsg:
        return 'C';
    case QtFatalMsg:
        return 'F';
    }
    return 'D';
}

bool isSpinfishCategory(const char *categoryName)
{
    return categoryName != nullptr && std::strncmp(categoryName, "spinfish.", 9) == 0;
}

bool envEnablesDebug()
{
    const QByteArray rules = qgetenv("QT_LOGGING_RULES");
    return rules.contains("spinfish") || rules.contains("default.debug=true");
}

void applyCategoryFilter(QLoggingCategory *category)
{
    if (g_prevCategoryFilter) {
        g_prevCategoryFilter(category);
    }

    if (!category || !isSpinfishCategory(category->categoryName())) {
        return;
    }

    const bool enabled = g_journalEnabled.load(std::memory_order_acquire);
    if (enabled) {
        category->setEnabled(QtDebugMsg, true);
        category->setEnabled(QtInfoMsg, true);
    } else if (!envEnablesDebug()) {
        category->setEnabled(QtDebugMsg, false);
        category->setEnabled(QtInfoMsg, true);
    }
}

void spinfishCategoryFilterA(QLoggingCategory *category)
{
    applyCategoryFilter(category);
}

void spinfishCategoryFilterB(QLoggingCategory *category)
{
    applyCategoryFilter(category);
}

void spinfishMessageHandler(QtMsgType type, const QMessageLogContext &context, const QString &msg)
{
    const char tag = levelTag(type);
    const char *cat = (context.category && context.category[0] != '\0')
                          ? context.category
                          : "default";

    if (isSpinfishCategory(cat) || type != QtDebugMsg) {
        const QString stamp = QDateTime::currentDateTime().toString(QStringLiteral("HH:mm:ss.zzz"));
        const QString line = QStringLiteral("%1 [%2] %3: %4")
                                 .arg(stamp, QString(QLatin1Char(tag)), QString::fromUtf8(cat), msg);
        QMutexLocker locker(&g_logMutex);
        g_logRing.push_back(line);
        while (static_cast<int>(g_logRing.size()) > DebugLog::kMaxBufferedLines) {
            g_logRing.pop_front();
        }
    }

    if (g_prevMessageHandler) {
        g_prevMessageHandler(type, context, msg);
    } else {
        const QByteArray catUtf8 = QByteArray(cat);
        const QByteArray msgUtf8 = msg.toUtf8();
        std::fprintf(stderr, "[%c] %s: %s\n", tag, catUtf8.constData(), msgUtf8.constData());
        std::fflush(stderr);
    }
}

} // namespace

void DebugLog::install()
{
    bool expected = false;
    if (!g_installed.compare_exchange_strong(expected, true, std::memory_order_acq_rel)) {
        return;
    }
    g_prevCategoryFilter = QLoggingCategory::installFilter(&spinfishCategoryFilterA);
    g_prevMessageHandler = qInstallMessageHandler(&spinfishMessageHandler);
}

void DebugLog::setJournalLoggingEnabled(bool enabled)
{
    const bool prev = g_journalEnabled.exchange(enabled, std::memory_order_acq_rel);
    if (g_installed.load(std::memory_order_acquire)) {
        // Alternate filter function pointers so Qt 5.6 always re-evaluates all categories.
        const bool useB = !g_useFilterB.load(std::memory_order_acquire);
        g_useFilterB.store(useB, std::memory_order_release);
        QLoggingCategory::installFilter(useB ? &spinfishCategoryFilterB : &spinfishCategoryFilterA);
    }
    if (prev != enabled) {
        qCInfo(lcSpinfishApp) << "Live journal debug logging"
                              << (enabled ? "enabled" : "disabled");
    }
}

bool DebugLog::isJournalLoggingEnabled()
{
    return g_journalEnabled.load(std::memory_order_acquire);
}

QStringList DebugLog::recentLogLines(int maxLines)
{
    QMutexLocker locker(&g_logMutex);
    const int total = static_cast<int>(g_logRing.size());
    const int count = (maxLines > 0) ? qMin(maxLines, total) : total;
    QStringList out;
    out.reserve(count);
    for (int i = total - count; i < total; ++i) {
        out.append(g_logRing.at(static_cast<size_t>(i)));
    }
    return out;
}

QString DebugLog::recentLogsText(int maxLines)
{
    return recentLogLines(maxLines).join(QLatin1Char('\n'));
}

void DebugLog::clearRecentLogs()
{
    QMutexLocker locker(&g_logMutex);
    g_logRing.clear();
}

} // namespace ma
