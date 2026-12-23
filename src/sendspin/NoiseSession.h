#pragma once

#include <QByteArray>
#include <QString>

#include <cstdint>

namespace ma {

/**
 * @brief Noise_KKpsk2_25519_{AESGCM,ChaChaPoly}_SHA256 handshake & AEAD transport.
 *
 * Implements the 2-message KKpsk2 pattern:
 *   -> s
 *   <- s
 *   ...
 *   -> e, es, ss
 *   <- e, ee, se, psk
 */
class NoiseSession
{
public:
    enum class Role {
        Initiator = 0,
        Responder
    };

    enum class CipherSuite {
        AesGcm = 0,
        ChaChaPoly
    };

    static constexpr int kKeySize = 32;
    static constexpr int kTagSize = 16;

    NoiseSession() = default;
    ~NoiseSession();

    /** @brief Generates a fresh X25519 static keypair for Direct Sendspin pairing. */
    static bool generateStaticKeyPair(QByteArray &privateKeyOut, QByteArray &publicKeyOut);

    /** @brief Default zeroed 32-byte PSK used when no custom PSK was configured. */
    static QByteArray defaultSentinelPsk();

    /** @brief Securely wipes all private keys, PSK, and cipher keys via OPENSSL_cleanse. */
    void clearSecrets();

    /** @brief Initializes Noise_KKpsk2 state with local static keys, server public key, and PSK. */
    bool initialize(Role role,
                    CipherSuite suite,
                    const QByteArray &localStaticPriv,
                    const QByteArray &localStaticPub,
                    const QByteArray &remoteStaticPub,
                    const QByteArray &psk,
                    const QByteArray &prologue = QByteArray());

    /** @brief Initiator step 1 (-> e, es, ss). */
    bool createHandshakeMessage1(const QByteArray &payload, QByteArray &messageOut, QString *errorOut = nullptr);
    bool processHandshakeMessage1(const QByteArray &message, QByteArray &payloadOut, QString *errorOut = nullptr);

    /** @brief Responder step 2 (<- e, ee, se, psk), completing the handshake via split(). */
    bool createHandshakeMessage2(const QByteArray &payload, QByteArray &messageOut, QString *errorOut = nullptr);
    bool processHandshakeMessage2(const QByteArray &message, QByteArray &payloadOut, QString *errorOut = nullptr);

    bool isHandshakeComplete() const;
    QByteArray handshakeHash() const;

    /** @brief AEAD-encrypts an outbound Noise transport frame with monotonic nonce. */
    bool encryptTransport(const QByteArray &plaintext, QByteArray &ciphertextOut, QString *errorOut = nullptr);

    /** @brief AEAD-decrypts an inbound Noise transport frame. */
    bool decryptTransport(const QByteArray &ciphertext, QByteArray &plaintextOut, QString *errorOut = nullptr);

private:
    struct CipherState {
        QByteArray key;
        uint64_t nonce = 0;
        bool hasKey = false;
    };

    void mixHash(const QByteArray &data);
    void mixKey(const QByteArray &ikm);
    void mixKeyAndHash(const QByteArray &ikm);
    bool encryptAndHash(const QByteArray &plaintext, QByteArray &out, QString *errorOut);
    bool decryptAndHash(const QByteArray &ciphertext, QByteArray &out, QString *errorOut);
    void split();

    bool aeadEncrypt(CipherState &cs, const QByteArray &ad, const QByteArray &pt, QByteArray &ctOut, QString *errorOut) const;
    bool aeadDecrypt(CipherState &cs, const QByteArray &ad, const QByteArray &ct, QByteArray &ptOut, QString *errorOut) const;
    QByteArray formatNonce(uint64_t n) const;

    static bool x25519Dh(const QByteArray &priv32, const QByteArray &pub32, QByteArray &sharedOut);
    static QByteArray sha256(const QByteArray &data);
    static QByteArray hmacSha256(const QByteArray &key, const QByteArray &data);
    static void hkdf2(const QByteArray &ck, const QByteArray &ikm, QByteArray &out1, QByteArray &out2);
    static void hkdf3(const QByteArray &ck, const QByteArray &ikm, QByteArray &out1, QByteArray &out2, QByteArray &out3);

    Role m_role = Role::Initiator;
    CipherSuite m_suite = CipherSuite::AesGcm;
    bool m_initialized = false;
    bool m_handshakeComplete = false;
    int m_step = 0;

    QByteArray m_sPriv;
    QByteArray m_sPub;
    QByteArray m_rsPub;
    QByteArray m_ePriv;
    QByteArray m_ePub;
    QByteArray m_rePub;
    QByteArray m_psk;

    QByteArray m_ck;
    QByteArray m_h;
    CipherState m_handshakeCipher;
    CipherState m_sendCipher;
    CipherState m_recvCipher;
};

} // namespace ma
