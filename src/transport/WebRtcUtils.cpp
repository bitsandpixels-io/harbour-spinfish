#include "transport/WebRtcUtils.h"

#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>

namespace ma {

namespace {

int base32Value(QChar ch)
{
    const ushort c = ch.unicode();
    if (c >= 'A' && c <= 'Z') {
        return c - 'A';
    }
    if (c >= '2' && c <= '7') {
        return 26 + (c - '2');
    }
    return -1;
}

bool parseSha256FingerprintPrefix(const QString &hexWithColons, QByteArray *out16)
{
    if (!out16) {
        return false;
    }
    QString clean;
    clean.reserve(hexWithColons.size());
    for (const QChar ch : hexWithColons) {
        if (ch == QLatin1Char(':')) {
            continue;
        }
        if (!((ch >= QLatin1Char('0') && ch <= QLatin1Char('9'))
              || (ch >= QLatin1Char('a') && ch <= QLatin1Char('f'))
              || (ch >= QLatin1Char('A') && ch <= QLatin1Char('F')))) {
            return false;
        }
        clean.append(ch);
    }
    if (clean.size() != 64) {
        return false;
    }
    const QByteArray full = QByteArray::fromHex(clean.toLatin1());
    if (full.size() != 32) {
        return false;
    }
    *out16 = full.left(WebRtcUtils::kRemoteIdFingerprintBytes);
    return true;
}

} // namespace

bool WebRtcUtils::isWebRtcUrl(const QUrl &url)
{
    return url.isValid() && url.scheme().compare(QStringLiteral("webrtc"), Qt::CaseInsensitive) == 0;
}

bool WebRtcUtils::isWebRtcUrlString(const QString &raw)
{
    const QString trimmed = raw.trimmed();
    return trimmed.startsWith(QStringLiteral("webrtc://"), Qt::CaseInsensitive)
           || trimmed.startsWith(QStringLiteral("ma-remote://"), Qt::CaseInsensitive);
}

QString WebRtcUtils::normalizeRemoteId(const QString &input)
{
    QString candidate = input.trimmed();
    if (candidate.startsWith(QStringLiteral("webrtc://"), Qt::CaseInsensitive)) {
        candidate = candidate.mid(9);
        const int slashIdx = candidate.indexOf(QLatin1Char('/'));
        if (slashIdx >= 0) {
            candidate = candidate.left(slashIdx);
        }
    } else if (candidate.startsWith(QStringLiteral("ma-remote://"), Qt::CaseInsensitive)) {
        candidate = candidate.mid(12);
        const int slashIdx = candidate.indexOf(QLatin1Char('/'));
        if (slashIdx >= 0) {
            candidate = candidate.left(slashIdx);
        }
    }

    QString cleaned;
    cleaned.reserve(candidate.size());
    for (const QChar ch : candidate) {
        if (ch.isSpace() || ch == QLatin1Char('-')) {
            continue;
        }
        cleaned.append(ch.toUpper());
    }

    if (cleaned.size() != kRemoteIdLength) {
        return QString();
    }
    for (const QChar ch : cleaned) {
        const ushort u = ch.unicode();
        const bool valid = (u >= 'A' && u <= 'Z')
                           || (u >= '3' && u <= '7')
                           || (u == '9');
        if (!valid) {
            return QString();
        }
    }
    if (decodeRemoteIdFingerprint(cleaned).size() != kRemoteIdFingerprintBytes) {
        return QString();
    }
    return cleaned;
}

QUrl WebRtcUtils::makeWebRtcUrl(const QString &remoteId)
{
    const QString norm = normalizeRemoteId(remoteId);
    if (norm.isEmpty()) {
        return QUrl();
    }
    QUrl url;
    url.setScheme(QStringLiteral("webrtc"));
    url.setHost(norm);
    return url;
}

QString WebRtcUtils::extractRemoteId(const QUrl &url)
{
    if (!isWebRtcUrl(url)) {
        return QString();
    }
    return normalizeRemoteId(url.host());
}

QByteArray WebRtcUtils::decodeBase32NoPad(const QString &encoded)
{
    if (encoded.isEmpty()) {
        return QByteArray();
    }
    QByteArray out;
    out.reserve((encoded.size() * 5) / 8);
    quint32 buffer = 0;
    int bitsLeft = 0;
    for (const QChar ch : encoded) {
        const int val = base32Value(ch.toUpper());
        if (val < 0) {
            return QByteArray();
        }
        buffer = (buffer << 5) | static_cast<quint32>(val);
        bitsLeft += 5;
        if (bitsLeft >= 8) {
            bitsLeft -= 8;
            out.append(static_cast<char>((buffer >> bitsLeft) & 0xFFU));
        }
    }
    return out;
}

QByteArray WebRtcUtils::decodeRemoteIdFingerprint(const QString &remoteId)
{
    QString b32 = remoteId.trimmed().toUpper();
    b32.replace(QLatin1Char('9'), QLatin1Char('2'));
    const QByteArray decoded = decodeBase32NoPad(b32);
    if (decoded.size() != kRemoteIdFingerprintBytes) {
        return QByteArray();
    }
    return decoded;
}

bool WebRtcUtils::verifyAndSanitizeSdp(const QString &sdp,
                                       const QString &remoteId,
                                       QString *sanitizedSdpOut,
                                       QString *errorOut)
{
    if (sdp.trimmed().isEmpty()) {
        if (errorOut) {
            *errorOut = QObject::tr("Empty remote SDP answer");
        }
        return false;
    }

    const QString normalizedId = normalizeRemoteId(remoteId);
    const QByteArray expected = decodeRemoteIdFingerprint(normalizedId);
    if (expected.size() != kRemoteIdFingerprintBytes) {
        if (errorOut) {
            *errorOut = QObject::tr("Invalid Remote ID format");
        }
        return false;
    }

    const QRegularExpression nonSha256Re(
        QStringLiteral("^a=fingerprint:(?!sha-256).*\\r?\\n?"),
        QRegularExpression::CaseInsensitiveOption | QRegularExpression::MultilineOption);
    QString sanitized = sdp;
    sanitized.remove(nonSha256Re);

    const QRegularExpression sha256Re(
        QStringLiteral("^a=fingerprint:sha-256\\s+([A-Fa-f0-9:]+)"),
        QRegularExpression::CaseInsensitiveOption | QRegularExpression::MultilineOption);
    QRegularExpressionMatchIterator it = sha256Re.globalMatch(sanitized);

    int matchCount = 0;
    while (it.hasNext()) {
        const QRegularExpressionMatch m = it.next();
        QByteArray fp16;
        if (!parseSha256FingerprintPrefix(m.captured(1), &fp16)) {
            if (errorOut) {
                *errorOut = QObject::tr("Malformed SHA-256 fingerprint in remote SDP");
            }
            return false;
        }
        if (fp16 != expected) {
            if (errorOut) {
                *errorOut = QObject::tr("Remote DTLS certificate fingerprint mismatch");
            }
            return false;
        }
        ++matchCount;
    }

    if (matchCount == 0) {
        if (errorOut) {
            *errorOut = QObject::tr("No SHA-256 fingerprint found in remote SDP");
        }
        return false;
    }

    if (sanitizedSdpOut) {
        *sanitizedSdpOut = sanitized;
    }
    return true;
}

QStringList WebRtcUtils::buildChunkFrames(const QByteArray &utf8Data,
                                          int maxMessageSize,
                                          int groupId)
{
    QStringList frames;
    if (utf8Data.size() >= kDataChannelInboundMaxBytes) {
        return frames;
    }

    const int effectiveMax = (maxMessageSize > 0) ? maxMessageSize : kDataChannelChunkSize;
    const int singleLimit = qMin(kDataChannelChunkSize, effectiveMax);
    if (utf8Data.size() <= singleLimit) {
        frames.append(QString::fromUtf8(utf8Data));
        return frames;
    }

    int pieceSize = qMin(kDataChannelChunkSize, ((effectiveMax - kDataChannelChunkOverhead) / 4) * 3);
    if (pieceSize < 1024) {
        pieceSize = 1024;
    }

    const int count = (utf8Data.size() + pieceSize - 1) / pieceSize;
    frames.reserve(count);
    for (int seq = 0; seq < count; ++seq) {
        const QByteArray piece = utf8Data.mid(seq * pieceSize, pieceSize);
        QJsonObject frame;
        frame.insert(QStringLiteral("type"), QStringLiteral("__chunk__"));
        frame.insert(QStringLiteral("id"), groupId);
        frame.insert(QStringLiteral("seq"), seq);
        frame.insert(QStringLiteral("count"), count);
        frame.insert(QStringLiteral("b64"), QString::fromLatin1(piece.toBase64()));
        frames.append(QString::fromUtf8(QJsonDocument(frame).toJson(QJsonDocument::Compact)));
    }
    return frames;
}

void DataChannelChunkAssembler::reset()
{
    m_hasActiveGroup = false;
    m_groupId = 0;
    m_count = 0;
    m_nextSeq = 0;
    m_buffer.clear();
}

DataChannelChunkAssembler::Status DataChannelChunkAssembler::processFrame(int groupId,
                                                                          int seq,
                                                                          int count,
                                                                          const QString &base64Payload,
                                                                          QString *assembledTextOut,
                                                                          QString *errorOut)
{
    if (count < 1 || seq < 0 || seq >= count) {
        reset();
        if (errorOut) {
            *errorOut = QObject::tr("Malformed DataChannel chunk metadata");
        }
        return Status::Error;
    }

    if (seq == 0) {
        if (m_hasActiveGroup) {
            reset();
            if (errorOut) {
                *errorOut = QObject::tr("Unexpected start of new chunk group before completion");
            }
            return Status::Error;
        }
        m_hasActiveGroup = true;
        m_groupId = groupId;
        m_count = count;
        m_nextSeq = 0;
        m_buffer.clear();
    } else if (!m_hasActiveGroup || groupId != m_groupId || count != m_count || seq != m_nextSeq) {
        reset();
        if (errorOut) {
            *errorOut = QObject::tr("Out-of-sequence DataChannel chunk frame");
        }
        return Status::Error;
    }

    const QByteArray rawB64 = base64Payload.toLatin1();
    if (rawB64.size() % 4 != 0) {
        reset();
        if (errorOut) {
            *errorOut = QObject::tr("Invalid base64 payload in DataChannel chunk");
        }
        return Status::Error;
    }
    for (int i = 0; i < rawB64.size(); ++i) {
        const char ch = rawB64.at(i);
        const bool ok = (ch >= 'A' && ch <= 'Z')
                        || (ch >= 'a' && ch <= 'z')
                        || (ch >= '0' && ch <= '9')
                        || ch == '+' || ch == '/' || ch == '=';
        if (!ok) {
            reset();
            if (errorOut) {
                *errorOut = QObject::tr("Invalid base64 payload in DataChannel chunk");
            }
            return Status::Error;
        }
    }
    const QByteArray decoded = QByteArray::fromBase64(rawB64);

    if (m_buffer.size() + decoded.size() >= WebRtcUtils::kDataChannelInboundMaxBytes) {
        reset();
        if (errorOut) {
            *errorOut = QObject::tr("Reassembled DataChannel message exceeds size limit");
        }
        return Status::Error;
    }

    m_buffer.append(decoded);
    ++m_nextSeq;

    if (m_nextSeq < m_count) {
        return Status::Incomplete;
    }

    const QByteArray completed = m_buffer;
    reset();

    if (assembledTextOut) {
        *assembledTextOut = QString::fromUtf8(completed);
    }
    return Status::Complete;
}

} // namespace ma
