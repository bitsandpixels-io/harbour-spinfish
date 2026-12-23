#include <QtTest/QtTest>

#include "sendspin/AudioDecoder.h"
#include "sendspin/SendspinPlayer.h"

#include <opus.h>

#include <cstring>
#include <vector>

namespace {

// Minimal valid 1-frame 16-bit stereo 48kHz constant-subframe (all zeros) FLAC stream
// or uncompressed verbatim FLAC frame for deterministic unit testing.
QByteArray makeVerbatimFlacFrame(int16_t leftVal, int16_t rightVal, int blockSizeSamples)
{
    // Build a valid FLAC frame header + 2 VERBATIM subframes + 0-padding + CRC16 (dr_flac verifies CRC or skip?)
    // Actually we can compute real CRC-8 and CRC-16 so dr_flac verifies it strictly!
    QByteArray frame;
    // Frame header: sync 0xFFF8, blocking=fixed (0), blocksize code=0111 (64? let's use 0x06 -> 8-bit blocksize-1),
    // sample rate 1010 (48kHz), channel=0001 (2ch independent), bps=100 (16-bit), reserved=0
    frame.append(static_cast<char>(0xFF));
    frame.append(static_cast<char>(0xF8));
    frame.append(static_cast<char>(0x6A)); // blocksize=0110 (8-bit (n-1) follows), sr=1010 (48kHz)
    frame.append(static_cast<char>(0x18)); // ch=0001 (2ch), bps=100 (16-bit), reserved=0
    frame.append(static_cast<char>(0x00)); // UTF-8 frame number = 0
    frame.append(static_cast<char>(blockSizeSamples - 1));

    // CRC-8 (poly 0x07) over header bytes
    uint8_t crc8 = 0;
    for (int i = 0; i < frame.size(); ++i) {
        crc8 ^= static_cast<uint8_t>(frame.at(i));
        for (int b = 0; b < 8; ++b) {
            crc8 = (crc8 & 0x80) ? static_cast<uint8_t>((crc8 << 1) ^ 0x07) : static_cast<uint8_t>(crc8 << 1);
        }
    }
    frame.append(static_cast<char>(crc8));

    // Subframe 0 (Left): 0-pad(1b) + type=000001 (VERBATIM) + wasted=0(1b) = 0x02
    frame.append(static_cast<char>(0x02));
    for (int i = 0; i < blockSizeSamples; ++i) {
        frame.append(static_cast<char>((leftVal >> 8) & 0xFF));
        frame.append(static_cast<char>(leftVal & 0xFF));
    }
    // Subframe 1 (Right): VERBATIM
    frame.append(static_cast<char>(0x02));
    for (int i = 0; i < blockSizeSamples; ++i) {
        frame.append(static_cast<char>((rightVal >> 8) & 0xFF));
        frame.append(static_cast<char>(rightVal & 0xFF));
    }

    // CRC-16 (poly 0x8005) over entire frame
    uint16_t crc16 = 0;
    for (int i = 0; i < frame.size(); ++i) {
        crc16 ^= static_cast<uint16_t>(static_cast<uint8_t>(frame.at(i))) << 8;
        for (int b = 0; b < 8; ++b) {
            crc16 = (crc16 & 0x8000) ? static_cast<uint16_t>((crc16 << 1) ^ 0x8005) : static_cast<uint16_t>(crc16 << 1);
        }
    }
    frame.append(static_cast<char>((crc16 >> 8) & 0xFF));
    frame.append(static_cast<char>(crc16 & 0xFF));
    return frame;
}

} // namespace

class AudioDecoderTest : public QObject
{
    Q_OBJECT

private slots:
    void decodesPcm16And24To32()
    {
        ma::AudioDecoder dec;
        QString err;
        QVERIFY(dec.configure(QStringLiteral("pcm"), 48000, 2, 24, QByteArray(), 32, &err));

        // 1 frame (L=+0x123456, R=-1) in 24-bit LE
        QByteArray pcm24;
        pcm24.append(char(0x56)).append(char(0x34)).append(char(0x12));
        pcm24.append(char(0xFF)).append(char(0xFF)).append(char(0xFF));

        QByteArray out;
        QVERIFY(dec.decodeChunk(pcm24, out, &err));
        QCOMPARE(out.size(), 8);
        const auto *s32 = reinterpret_cast<const int32_t *>(out.constData());
        QCOMPARE(s32[0], int32_t(0x12345600));
        QCOMPARE(s32[1], int32_t(-256));
    }

    void decodesOpusFrame()
    {
        int opusErr = OPUS_OK;
        OpusEncoder *enc = opus_encoder_create(48000, 2, OPUS_APPLICATION_AUDIO, &opusErr);
        QVERIFY(enc != nullptr);
        QCOMPARE(opusErr, OPUS_OK);

        // Encode 960 frames (20 ms @ 48 kHz)
        std::vector<opus_int16> inPcm(960 * 2, 1000);
        unsigned char packet[1024];
        const int encodedLen = opus_encode(enc, inPcm.data(), 960, packet, sizeof(packet));
        opus_encoder_destroy(enc);
        QVERIFY(encodedLen > 0);

        ma::AudioDecoder dec;
        QString err;
        QVERIFY(dec.configure(QStringLiteral("opus"), 48000, 2, 16, QByteArray(), 16, &err));
        QByteArray out;
        QVERIFY(dec.decodeChunk(QByteArray(reinterpret_cast<const char *>(packet), encodedLen), out, &err));
        QCOMPARE(out.size(), 960 * 2 * 2);
    }

    void decodesFlacStreamChunk()
    {
        const QByteArray hdr = ma::AudioDecoder::buildFlacStreamInfoHeader(48000, 2, 16);
        const QByteArray flacFrame = makeVerbatimFlacFrame(1234, -5678, 64);

        ma::AudioDecoder dec;
        QString err;
        QVERIFY(dec.configure(QStringLiteral("flac"), 48000, 2, 16, hdr, 16, &err));

        QByteArray out;
        QVERIFY2(dec.decodeChunk(flacFrame, out, &err), qPrintable(err));
        QCOMPARE(out.size(), 64 * 2 * 2);
        const auto *s16 = reinterpret_cast<const int16_t *>(out.constData());
        QCOMPARE(s16[0], int16_t(1234));
        QCOMPARE(s16[1], int16_t(-5678));
    }

    void parsesBinaryAudioHeader()
    {
        QByteArray frame;
        frame.append(char(4));
        // int64 BE: 0x00000000000F4240 = 1,000,000
        frame.append(QByteArray::fromHex("00000000000F4240"));
        // uint32 BE: 0x00004E20 = 20,000
        frame.append(QByteArray::fromHex("00004E20"));
        frame.append("AUDIO");

        qint64 ts = 0;
        quint32 ahead = 0;
        QByteArray payload;
        QVERIFY(ma::SendspinPlayer::parseAudioBinaryFrame(frame, ts, ahead, payload));
        QCOMPARE(ts, qint64(1000000));
        QCOMPARE(ahead, quint32(20000));
        QCOMPARE(payload, QByteArray("AUDIO"));

        // 9-byte legacy header parsing
        QByteArray legacy;
        legacy.append(char(4));
        legacy.append(QByteArray::fromHex("00000000000F4240"));
        legacy.append("LEGACY9");
        ts = 0;
        ahead = 999;
        payload.clear();
        QVERIFY(ma::SendspinPlayer::parseAudioBinaryFrame(legacy, ts, ahead, payload, 9));
        QCOMPARE(ts, qint64(1000000));
        QCOMPARE(ahead, quint32(0));
        QCOMPARE(payload, QByteArray("LEGACY9"));
    }

    void decodesSplitFlacChunksAndNonLastHeader()
    {
        QByteArray hdr = ma::AudioDecoder::buildFlacStreamInfoHeader(48000, 2, 16);
        // Clear isLast bit to verify configure() normalizes 42-byte STREAMINFO headers.
        hdr[4] = static_cast<char>(static_cast<unsigned char>(hdr[4]) & 0x7FU);
        const QByteArray flacFrame = makeVerbatimFlacFrame(4321, -1234, 64);
        const int splitAt = flacFrame.size() / 2;

        ma::AudioDecoder dec;
        QString err;
        QVERIFY(dec.configure(QStringLiteral("flac"), 48000, 2, 16, hdr, 16, &err));

        QByteArray out1;
        QVERIFY2(dec.decodeChunk(flacFrame.left(splitAt), out1, &err), qPrintable(err));
        QCOMPARE(out1.size(), 0);

        QByteArray out2;
        QVERIFY2(dec.decodeChunk(flacFrame.mid(splitAt), out2, &err), qPrintable(err));
        QCOMPARE(out2.size(), 64 * 2 * 2);
        const auto *s16 = reinterpret_cast<const int16_t *>(out2.constData());
        QCOMPARE(s16[0], int16_t(4321));
        QCOMPARE(s16[1], int16_t(-1234));
    }

    void rejectsOutOfBoundsConfigurationAndUnsupportedPcm()
    {
        ma::AudioDecoder dec;
        QString err;
        QVERIFY(!dec.configure(QStringLiteral("pcm"), 0, 2, 16, QByteArray(), 16, &err));
        QVERIFY(!err.isEmpty());
        err.clear();
        QVERIFY(!dec.configure(QStringLiteral("pcm"), 48000, 1000000000, 16, QByteArray(), 16, &err));
        QVERIFY(!err.isEmpty());
        err.clear();
        QVERIFY(!dec.configure(QStringLiteral("pcm"), 48000, 2, 128, QByteArray(), 16, &err));
        QVERIFY(!err.isEmpty());
        err.clear();
        QVERIFY(!dec.configure(QStringLiteral("pcm"), 48000, 2, 16, QByteArray(), 24, &err));
        QVERIFY(!err.isEmpty());
    }

    void decodesUnalignedPcm16And32Cleanly()
    {
        ma::AudioDecoder dec;
        QString err;
        QVERIFY(dec.configure(QStringLiteral("pcm"), 48000, 2, 16, QByteArray(), 32, &err));

        // Shift payload by 1 byte inside an allocated buffer to ensure unaligned address.
        QByteArray raw(5, '\0');
        raw[1] = static_cast<char>(0x34);
        raw[2] = static_cast<char>(0x12);
        raw[3] = static_cast<char>(0x00);
        raw[4] = static_cast<char>(0x80);
        const QByteArray unaligned = QByteArray::fromRawData(raw.constData() + 1, 4);

        QByteArray out;
        QVERIFY(dec.decodeChunk(unaligned, out, &err));
        QCOMPARE(out.size(), 8);
    }
};

QTEST_MAIN(AudioDecoderTest)
#include "tst_audiodecoder.moc"
