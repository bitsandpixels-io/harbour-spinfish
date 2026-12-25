#include "sendspin/ClockSyncFilter.h"

#include <QReadLocker>
#include <QWriteLocker>

#include <algorithm>
#include <cmath>

#ifdef __linux__
#include <time.h>
#endif

namespace ma {

namespace {
constexpr int kMaxRttWindow = 15;
constexpr int kMaxRegressionPoints = 32;
constexpr double kClockJumpResetThresholdUs = 250000.0; // 250 ms

#if defined(__linux__) && defined(CLOCK_BOOTTIME)
bool readBootTimeUs(int64_t &outUs)
{
    struct timespec ts;
    if (clock_gettime(CLOCK_BOOTTIME, &ts) != 0) {
        return false;
    }
    outUs = static_cast<int64_t>(ts.tv_sec) * 1000000LL + static_cast<int64_t>(ts.tv_nsec) / 1000LL;
    return true;
}
#endif
} // namespace

ClockSyncFilter::ClockSyncFilter()
{
    m_clock.start();
#if defined(__linux__) && defined(CLOCK_BOOTTIME)
    int64_t bootUs = 0;
    if (readBootTimeUs(bootUs)) {
        m_bootOriginUs = bootUs;
        m_useBootTime = true;
    }
#endif
}

void ClockSyncFilter::reset()
{
    QWriteLocker locker(&m_lock);
    m_rttWindow.clear();
    m_points.clear();
    m_originLocalUs = 0;
    m_lastRttUs = 0;
    m_interceptUs = 0.0;
    m_slopeUsPerSec = 0.0;
    m_acceptedCount = 0;
    m_rejectedCount = 0;
}

int64_t ClockSyncFilter::nowLocalUs() const
{
#if defined(__linux__) && defined(CLOCK_BOOTTIME)
    if (m_useBootTime) {
        int64_t bootUs = 0;
        if (readBootTimeUs(bootUs)) {
            return bootUs - m_bootOriginUs;
        }
    }
#endif
    return static_cast<int64_t>(m_clock.nsecsElapsed() / 1000LL);
}

bool ClockSyncFilter::addSample(int64_t t1LocalUs,
                                int64_t t2ServerUs,
                                int64_t t3ServerUs,
                                int64_t t4LocalUs)
{
    QWriteLocker locker(&m_lock);
    const int64_t rtt = (t4LocalUs - t1LocalUs) - (t3ServerUs - t2ServerUs);
    if (rtt < 0) {
        ++m_rejectedCount;
        return false;
    }

    if (m_rttWindow.size() >= 3) {
        QVector<int64_t> sorted = m_rttWindow;
        std::sort(sorted.begin(), sorted.end());
        const int64_t median = sorted.at(sorted.size() / 2);
        // Reject RTT spikes > 2x median (with 2ms floor for very low-RTT LANs).
        const int64_t threshold = std::max<int64_t>(median * 2, 2000);
        if (rtt > threshold) {
            ++m_rejectedCount;
            return false;
        }
    }

    m_lastRttUs = rtt;
    m_rttWindow.append(rtt);
    if (m_rttWindow.size() > kMaxRttWindow) {
        m_rttWindow.removeFirst();
    }

    const int64_t localMidUs = (t1LocalUs + t4LocalUs) / 2;
    const double measuredOffsetUs =
        (static_cast<double>(t2ServerUs - t1LocalUs) + static_cast<double>(t3ServerUs - t4LocalUs)) * 0.5;

    // If a valid low-RTT sample jumps by >250ms (e.g., OS sleep without CLOCK_BOOTTIME or
    // server clock step), reset history immediately so we don't average stale offsets.
    if (m_acceptedCount > 0) {
        const double prevXSec = static_cast<double>(localMidUs - m_originLocalUs) / 1000000.0;
        const double predictedOffsetUs = m_interceptUs + m_slopeUsPerSec * prevXSec;
        if (std::abs(measuredOffsetUs - predictedOffsetUs) > kClockJumpResetThresholdUs) {
            m_rttWindow.clear();
            m_points.clear();
            m_originLocalUs = 0;
            m_interceptUs = 0.0;
            m_slopeUsPerSec = 0.0;
            m_acceptedCount = 0;
            m_rttWindow.append(rtt);
        }
    }

    if (m_acceptedCount == 0) {
        m_originLocalUs = localMidUs;
    }

    RegressionPoint pt;
    pt.xSec = static_cast<double>(localMidUs - m_originLocalUs) / 1000000.0;
    pt.offsetUs = measuredOffsetUs;
    m_points.append(pt);
    if (m_points.size() > kMaxRegressionPoints) {
        m_points.removeFirst();
    }

    ++m_acceptedCount;
    recomputeRegression();
    return true;
}

bool ClockSyncFilter::isSynchronized() const
{
    QReadLocker locker(&m_lock);
    return m_acceptedCount > 0;
}

int ClockSyncFilter::sampleCount() const
{
    QReadLocker locker(&m_lock);
    return m_acceptedCount;
}

int ClockSyncFilter::rejectedCount() const
{
    QReadLocker locker(&m_lock);
    return m_rejectedCount;
}

int64_t ClockSyncFilter::lastRttUs() const
{
    QReadLocker locker(&m_lock);
    return m_lastRttUs;
}

int64_t ClockSyncFilter::minRttUs() const
{
    QReadLocker locker(&m_lock);
    if (m_rttWindow.isEmpty()) {
        return 0;
    }
    return *std::min_element(m_rttWindow.cbegin(), m_rttWindow.cend());
}

int64_t ClockSyncFilter::medianRttUs() const
{
    QReadLocker locker(&m_lock);
    if (m_rttWindow.isEmpty()) {
        return 0;
    }
    QVector<int64_t> sorted = m_rttWindow;
    std::sort(sorted.begin(), sorted.end());
    return sorted.at(sorted.size() / 2);
}

bool ClockSyncFilter::usingBootTime() const
{
    return m_useBootTime;
}

int64_t ClockSyncFilter::offsetUs() const
{
    QReadLocker locker(&m_lock);
    if (m_acceptedCount == 0) {
        return 0;
    }
    const double xNow = static_cast<double>(nowLocalUs() - m_originLocalUs) / 1000000.0;
    return static_cast<int64_t>(std::llround(m_interceptUs + m_slopeUsPerSec * xNow));
}

double ClockSyncFilter::driftPpm() const
{
    QReadLocker locker(&m_lock);
    return m_slopeUsPerSec;
}

int64_t ClockSyncFilter::serverToLocalUs(int64_t serverTsUs) const
{
    QReadLocker locker(&m_lock);
    if (m_acceptedCount == 0) {
        return serverTsUs;
    }
    // server = local + intercept + slope * (local - origin) / 1e6
    // => local ≈ server - offset(local_est)
    const double denom = 1.0 + (m_slopeUsPerSec / 1000000.0);
    const double num = static_cast<double>(serverTsUs - m_originLocalUs) - m_interceptUs;
    const double localDelta = (std::abs(denom) > 1e-6) ? (num / denom) : num;
    return m_originLocalUs + static_cast<int64_t>(std::llround(localDelta));
}

int64_t ClockSyncFilter::localToServerUs(int64_t localTsUs) const
{
    QReadLocker locker(&m_lock);
    if (m_acceptedCount == 0) {
        return localTsUs;
    }
    const double xSec = static_cast<double>(localTsUs - m_originLocalUs) / 1000000.0;
    const double offset = m_interceptUs + m_slopeUsPerSec * xSec;
    return localTsUs + static_cast<int64_t>(std::llround(offset));
}

void ClockSyncFilter::recomputeRegression()
{
    if (m_points.isEmpty()) {
        return;
    }
    if (m_points.size() == 1) {
        m_interceptUs = m_points.first().offsetUs;
        m_slopeUsPerSec = 0.0;
        return;
    }

    double sumX = 0.0;
    double sumY = 0.0;
    for (const RegressionPoint &p : m_points) {
        sumX += p.xSec;
        sumY += p.offsetUs;
    }
    const double n = static_cast<double>(m_points.size());
    const double meanX = sumX / n;
    const double meanY = sumY / n;

    double num = 0.0;
    double den = 0.0;
    for (const RegressionPoint &p : m_points) {
        const double dx = p.xSec - meanX;
        num += dx * (p.offsetUs - meanY);
        den += dx * dx;
    }

    if (den > 1e-6) {
        const double slope = num / den;
        // Clamp oscillator drift to realistic +/- 500 ppm to guard noisy startup points.
        m_slopeUsPerSec = std::max(-500.0, std::min(500.0, slope));
    } else {
        m_slopeUsPerSec = 0.0;
    }
    m_interceptUs = meanY - m_slopeUsPerSec * meanX;
}

} // namespace ma
