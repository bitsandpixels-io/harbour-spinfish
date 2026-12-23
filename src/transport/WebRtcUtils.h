#pragma once

#include <QByteArray>
#include <QString>
#include <QStringList>
#include <QUrl>

namespace ma {

/**
 * @brief Pure protocol, DTLS fingerprint pinning, and DataChannel chunking
 *        helpers for Music Assistant WebRTC Remote Access.
 */
class WebRtcUtils
{
public:
    static constexpr int kRemoteIdLength = 26;
    static constexpr int kRemoteIdFingerprintBytes = 16;
    static constexpr int kDataChannelChunkSize = 64 * 1024;
    static constexpr int kDataChannelChunkOverhead = 128;
    static constexpr int kDataChannelInboundMaxBytes = 4 * 1024 * 1024;

    /** @brief True if url uses the `webrtc://` scheme. */
    static bool isWebRtcUrl(const QUrl &url);

    /** @brief True if raw text starts with `webrtc://` or `ma-remote://`. */
    static bool isWebRtcUrlString(const QString &raw);

    /** @brief Strips prefixes/dashes/spaces and validates the 26-char custom Base32 Remote ID. */
    static QString normalizeRemoteId(const QString &input);

    /** @brief Builds a canonical `webrtc://<remoteId>` URL (empty if invalid). */
    static QUrl makeWebRtcUrl(const QString &remoteId);
    static QString extractRemoteId(const QUrl &url);

    /** @brief Decodes a Remote ID ('9' -> '2', Base32) into its 16-byte SHA-256 fingerprint prefix. */
    static QByteArray decodeRemoteIdFingerprint(const QString &remoteId);
    static QByteArray decodeBase32NoPad(const QString &encoded);

    /**
     * @brief Strips non-SHA-256 fingerprints and verifies that every SHA-256
     *        fingerprint in @p sdp matches the 128-bit digest encoded in @p remoteId.
     */
    static bool verifyAndSanitizeSdp(const QString &sdp,
                                     const QString &remoteId,
                                     QString *sanitizedSdpOut,
                                     QString *errorOut = nullptr);

    /**
     * @brief Splits oversized UTF-8 payloads into "__chunk__" JSON frames so
     *        each frame fits within @p maxMessageSize.
     */
    static QStringList buildChunkFrames(const QByteArray &utf8Data,
                                        int maxMessageSize,
                                        int groupId);
};

/**
 * @brief Reassembles inbound "__chunk__" DataChannel frames matching
 *        Music Assistant's remote_access/gateway.py protocol.
 */
class DataChannelChunkAssembler
{
public:
    enum class Status {
        Incomplete = 0,
        Complete,
        Error
    };

    void reset();
    Status processFrame(int groupId,
                        int seq,
                        int count,
                        const QString &base64Payload,
                        QString *assembledTextOut,
                        QString *errorOut = nullptr);

private:
    bool m_hasActiveGroup = false;
    int m_groupId = 0;
    int m_count = 0;
    int m_nextSeq = 0;
    QByteArray m_buffer;
};

} // namespace ma
