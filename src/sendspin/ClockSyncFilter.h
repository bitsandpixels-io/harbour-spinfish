#pragma once

#include <QElapsedTimer>
#include <QReadWriteLock>
#include <QVector>

#include <cstdint>

namespace ma {

/**
 * @brief NTP-style RTT outlier rejection + linear regression clock filter
 *        mapping Sendspin server timestamps (us) to local monotonic timestamps (us).
 */
class ClockSyncFilter
{
public:
    ClockSyncFilter();

    /** @brief Clears RTT history and clock regression (call on disconnect or network handoff). */
    void reset();

    /** @brief Monotonic local timestamp in microseconds. */
    int64_t nowLocalUs() const;

    /**
     * @brief Ingest a server/time response.
     * @param t1LocalUs client_transmitted
     * @param t2ServerUs server_received
     * @param t3ServerUs server_transmitted
     * @param t4LocalUs local reception timestamp
     * @return true if sample was accepted, false if rejected as an RTT spike.
     */
    bool addSample(int64_t t1LocalUs,
                   int64_t t2ServerUs,
                   int64_t t3ServerUs,
                   int64_t t4LocalUs);

    bool isSynchronized() const;
    int sampleCount() const;
    int rejectedCount() const;
    int64_t lastRttUs() const;
    int64_t minRttUs() const;
    int64_t medianRttUs() const;
    int64_t offsetUs() const;
    double driftPpm() const;
    bool usingBootTime() const;

    /** @brief Maps a Sendspin server timestamp (us) into the local monotonic clock domain. */
    int64_t serverToLocalUs(int64_t serverTsUs) const;

    /** @brief Inverse mapping from local monotonic time (us) to server clock (us). */
    int64_t localToServerUs(int64_t localTsUs) const;

private:
    struct RegressionPoint {
        double xSec = 0.0;    // (localMidUs - originUs) / 1e6
        double offsetUs = 0.0; // server - local
    };

    void recomputeRegression();

    mutable QReadWriteLock m_lock;
    QElapsedTimer m_clock;
    int64_t m_bootOriginUs = 0;
    bool m_useBootTime = false;
    QVector<int64_t> m_rttWindow;
    QVector<RegressionPoint> m_points;
    int64_t m_originLocalUs = 0;
    int64_t m_lastRttUs = 0;
    double m_interceptUs = 0.0; // offset at m_originLocalUs
    double m_slopeUsPerSec = 0.0;
    int m_acceptedCount = 0;
    int m_rejectedCount = 0;
};

} // namespace ma
