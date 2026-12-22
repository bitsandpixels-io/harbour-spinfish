#include "sendspin/NoiseSession.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QMessageAuthenticationCode>

#include <openssl/crypto.h>
#include <openssl/evp.h>

#include <cstring>

namespace ma {

namespace {

void cleanseBytes(QByteArray &buf)
{
    if (!buf.isEmpty()) {
        OPENSSL_cleanse(buf.data(), static_cast<size_t>(buf.size()));
    }
    buf.clear();
}

QByteArray protocolNameForSuite(NoiseSession::CipherSuite suite)
{
    if (suite == NoiseSession::CipherSuite::ChaChaPoly) {
        return QByteArrayLiteral("Noise_KKpsk2_25519_ChaChaPoly_SHA256");
    }
    return QByteArrayLiteral("Noise_KKpsk2_25519_AESGCM_SHA256");
}

} // namespace

NoiseSession::~NoiseSession()
{
    clearSecrets();
}

void NoiseSession::clearSecrets()
{
    cleanseBytes(m_sPriv);
    cleanseBytes(m_sPub);
    cleanseBytes(m_rsPub);
    cleanseBytes(m_ePriv);
    cleanseBytes(m_ePub);
    cleanseBytes(m_rePub);
    cleanseBytes(m_psk);
    cleanseBytes(m_ck);
    cleanseBytes(m_h);
    cleanseBytes(m_handshakeCipher.key);
    m_handshakeCipher.nonce = 0;
    m_handshakeCipher.hasKey = false;
    cleanseBytes(m_sendCipher.key);
    m_sendCipher.nonce = 0;
    m_sendCipher.hasKey = false;
    cleanseBytes(m_recvCipher.key);
    m_recvCipher.nonce = 0;
    m_recvCipher.hasKey = false;
    m_initialized = false;
    m_handshakeComplete = false;
    m_step = 0;
}

bool NoiseSession::generateStaticKeyPair(QByteArray &privateKeyOut, QByteArray &publicKeyOut)
{
    EVP_PKEY_CTX *pctx = EVP_PKEY_CTX_new_id(EVP_PKEY_X25519, nullptr);
    if (!pctx) {
        return false;
    }
    EVP_PKEY *pkey = nullptr;
    bool ok = false;
    if (EVP_PKEY_keygen_init(pctx) == 1 && EVP_PKEY_keygen(pctx, &pkey) == 1 && pkey) {
        size_t privLen = kKeySize;
        size_t pubLen = kKeySize;
        privateKeyOut.resize(kKeySize);
        publicKeyOut.resize(kKeySize);
        if (EVP_PKEY_get_raw_private_key(pkey, reinterpret_cast<unsigned char *>(privateKeyOut.data()), &privLen) == 1
            && EVP_PKEY_get_raw_public_key(pkey, reinterpret_cast<unsigned char *>(publicKeyOut.data()), &pubLen) == 1
            && privLen == kKeySize && pubLen == kKeySize) {
            ok = true;
        }
        EVP_PKEY_free(pkey);
    }
    EVP_PKEY_CTX_free(pctx);
    return ok;
}

QByteArray NoiseSession::defaultSentinelPsk()
{
    return QCryptographicHash::hash(QByteArrayLiteral("sendspin-sentinel-psk-v1"),
                                    QCryptographicHash::Sha256);
}

bool NoiseSession::initialize(Role role,
                              CipherSuite suite,
                              const QByteArray &localStaticPriv,
                              const QByteArray &localStaticPub,
                              const QByteArray &remoteStaticPub,
                              const QByteArray &psk,
                              const QByteArray &prologue)
{
    if (localStaticPriv.size() != kKeySize
        || localStaticPub.size() != kKeySize
        || remoteStaticPub.size() != kKeySize
        || psk.size() != kKeySize) {
        return false;
    }

    m_role = role;
    m_suite = suite;
    m_sPriv = localStaticPriv;
    m_sPub = localStaticPub;
    m_rsPub = remoteStaticPub;
    m_psk = psk;
    m_ePriv.clear();
    m_ePub.clear();
    m_rePub.clear();
    m_handshakeCipher = CipherState{};
    m_sendCipher = CipherState{};
    m_recvCipher = CipherState{};
    m_handshakeComplete = false;
    m_step = 0;

    const QByteArray protoName = protocolNameForSuite(suite);
    if (protoName.size() <= kKeySize) {
        m_h = protoName;
        m_h.append(QByteArray(kKeySize - protoName.size(), '\0'));
    } else {
        m_h = sha256(protoName);
    }
    m_ck = m_h;

    mixHash(prologue);
    if (m_role == Role::Initiator) {
        mixHash(m_sPub);
        mixHash(m_rsPub);
    } else {
        mixHash(m_rsPub);
        mixHash(m_sPub);
    }

    m_initialized = true;
    return true;
}

bool NoiseSession::createHandshakeMessage1(const QByteArray &payload,
                                           QByteArray &messageOut,
                                           QString *errorOut)
{
    if (!m_initialized || m_role != Role::Initiator || m_step != 0) {
        if (errorOut) {
            *errorOut = QCoreApplication::translate("ma::NoiseSession", "Invalid state for handshake message 1");
        }
        return false;
    }

    if (!generateStaticKeyPair(m_ePriv, m_ePub)) {
        if (errorOut) {
            *errorOut = QCoreApplication::translate("ma::NoiseSession", "Failed to generate ephemeral X25519 keypair");
        }
        return false;
    }

    mixHash(m_ePub);

    QByteArray dhEs;
    if (!x25519Dh(m_ePriv, m_rsPub, dhEs)) {
        if (errorOut) {
            *errorOut = QCoreApplication::translate("ma::NoiseSession", "X25519 DH (es) failed");
        }
        return false;
    }
    mixKey(dhEs);
    cleanseBytes(dhEs);

    QByteArray dhSs;
    if (!x25519Dh(m_sPriv, m_rsPub, dhSs)) {
        if (errorOut) {
            *errorOut = QCoreApplication::translate("ma::NoiseSession", "X25519 DH (ss) failed");
        }
        return false;
    }
    mixKey(dhSs);
    cleanseBytes(dhSs);

    QByteArray encPayload;
    if (!encryptAndHash(payload, encPayload, errorOut)) {
        return false;
    }

    messageOut = m_ePub + encPayload;
    m_step = 1;
    return true;
}

bool NoiseSession::processHandshakeMessage1(const QByteArray &message,
                                            QByteArray &payloadOut,
                                            QString *errorOut)
{
    if (!m_initialized || m_role != Role::Responder || m_step != 0) {
        if (errorOut) {
            *errorOut = QCoreApplication::translate("ma::NoiseSession", "Invalid state for processing handshake message 1");
        }
        return false;
    }
    if (message.size() < kKeySize) {
        if (errorOut) {
            *errorOut = QCoreApplication::translate("ma::NoiseSession", "Handshake message 1 too short");
        }
        return false;
    }

    m_rePub = message.left(kKeySize);
    mixHash(m_rePub);

    QByteArray dhEs;
    if (!x25519Dh(m_sPriv, m_rePub, dhEs)) {
        if (errorOut) {
            *errorOut = QCoreApplication::translate("ma::NoiseSession", "X25519 DH (es) failed");
        }
        return false;
    }
    mixKey(dhEs);
    cleanseBytes(dhEs);

    QByteArray dhSs;
    if (!x25519Dh(m_sPriv, m_rsPub, dhSs)) {
        if (errorOut) {
            *errorOut = QCoreApplication::translate("ma::NoiseSession", "X25519 DH (ss) failed");
        }
        return false;
    }
    mixKey(dhSs);
    cleanseBytes(dhSs);

    if (!decryptAndHash(message.mid(kKeySize), payloadOut, errorOut)) {
        return false;
    }

    m_step = 1;
    return true;
}

bool NoiseSession::createHandshakeMessage2(const QByteArray &payload,
                                           QByteArray &messageOut,
                                           QString *errorOut)
{
    if (!m_initialized || m_role != Role::Responder || m_step != 1) {
        if (errorOut) {
            *errorOut = QCoreApplication::translate("ma::NoiseSession", "Invalid state for handshake message 2");
        }
        return false;
    }

    if (!generateStaticKeyPair(m_ePriv, m_ePub)) {
        if (errorOut) {
            *errorOut = QCoreApplication::translate("ma::NoiseSession", "Failed to generate responder ephemeral X25519 keypair");
        }
        return false;
    }

    mixHash(m_ePub);

    QByteArray dhEe;
    if (!x25519Dh(m_ePriv, m_rePub, dhEe)) {
        if (errorOut) {
            *errorOut = QCoreApplication::translate("ma::NoiseSession", "X25519 DH (ee) failed");
        }
        return false;
    }
    mixKey(dhEe);
    cleanseBytes(dhEe);

    QByteArray dhSe;
    if (!x25519Dh(m_ePriv, m_rsPub, dhSe)) {
        if (errorOut) {
            *errorOut = QCoreApplication::translate("ma::NoiseSession", "X25519 DH (se) failed");
        }
        return false;
    }
    mixKey(dhSe);
    cleanseBytes(dhSe);

    mixKeyAndHash(m_psk);

    QByteArray encPayload;
    if (!encryptAndHash(payload, encPayload, errorOut)) {
        return false;
    }

    messageOut = m_ePub + encPayload;
    split();
    m_step = 2;
    m_handshakeComplete = true;
    return true;
}

bool NoiseSession::processHandshakeMessage2(const QByteArray &message,
                                            QByteArray &payloadOut,
                                            QString *errorOut)
{
    if (!m_initialized || m_role != Role::Initiator || m_step != 1) {
        if (errorOut) {
            *errorOut = QCoreApplication::translate("ma::NoiseSession", "Invalid state for processing handshake message 2");
        }
        return false;
    }
    if (message.size() < kKeySize) {
        if (errorOut) {
            *errorOut = QCoreApplication::translate("ma::NoiseSession", "Handshake message 2 too short");
        }
        return false;
    }

    m_rePub = message.left(kKeySize);
    mixHash(m_rePub);

    QByteArray dhEe;
    if (!x25519Dh(m_ePriv, m_rePub, dhEe)) {
        if (errorOut) {
            *errorOut = QCoreApplication::translate("ma::NoiseSession", "X25519 DH (ee) failed");
        }
        return false;
    }
    mixKey(dhEe);
    cleanseBytes(dhEe);

    QByteArray dhSe;
    if (!x25519Dh(m_sPriv, m_rePub, dhSe)) {
        if (errorOut) {
            *errorOut = QCoreApplication::translate("ma::NoiseSession", "X25519 DH (se) failed");
        }
        return false;
    }
    mixKey(dhSe);
    cleanseBytes(dhSe);

    mixKeyAndHash(m_psk);

    if (!decryptAndHash(message.mid(kKeySize), payloadOut, errorOut)) {
        return false;
    }

    split();
    m_step = 2;
    m_handshakeComplete = true;
    return true;
}

bool NoiseSession::isHandshakeComplete() const
{
    return m_handshakeComplete;
}

QByteArray NoiseSession::handshakeHash() const
{
    return m_h;
}

bool NoiseSession::encryptTransport(const QByteArray &plaintext,
                                    QByteArray &ciphertextOut,
                                    QString *errorOut)
{
    if (!m_handshakeComplete) {
        if (errorOut) {
            *errorOut = QCoreApplication::translate("ma::NoiseSession", "Noise handshake is not complete");
        }
        return false;
    }
    return aeadEncrypt(m_sendCipher, QByteArray(), plaintext, ciphertextOut, errorOut);
}

bool NoiseSession::decryptTransport(const QByteArray &ciphertext,
                                    QByteArray &plaintextOut,
                                    QString *errorOut)
{
    if (!m_handshakeComplete) {
        if (errorOut) {
            *errorOut = QCoreApplication::translate("ma::NoiseSession", "Noise handshake is not complete");
        }
        return false;
    }
    return aeadDecrypt(m_recvCipher, QByteArray(), ciphertext, plaintextOut, errorOut);
}

void NoiseSession::mixHash(const QByteArray &data)
{
    m_h = sha256(m_h + data);
}

void NoiseSession::mixKey(const QByteArray &ikm)
{
    QByteArray newCk;
    QByteArray tempK;
    hkdf2(m_ck, ikm, newCk, tempK);
    m_ck = newCk;
    m_handshakeCipher.key = tempK;
    m_handshakeCipher.nonce = 0;
    m_handshakeCipher.hasKey = true;
}

void NoiseSession::mixKeyAndHash(const QByteArray &ikm)
{
    QByteArray newCk;
    QByteArray tempH;
    QByteArray tempK;
    hkdf3(m_ck, ikm, newCk, tempH, tempK);
    m_ck = newCk;
    mixHash(tempH);
    m_handshakeCipher.key = tempK;
    m_handshakeCipher.nonce = 0;
    m_handshakeCipher.hasKey = true;
}

bool NoiseSession::encryptAndHash(const QByteArray &plaintext, QByteArray &out, QString *errorOut)
{
    if (m_handshakeCipher.hasKey) {
        if (!aeadEncrypt(m_handshakeCipher, m_h, plaintext, out, errorOut)) {
            return false;
        }
    } else {
        out = plaintext;
    }
    mixHash(out);
    return true;
}

bool NoiseSession::decryptAndHash(const QByteArray &ciphertext, QByteArray &out, QString *errorOut)
{
    if (m_handshakeCipher.hasKey) {
        if (!aeadDecrypt(m_handshakeCipher, m_h, ciphertext, out, errorOut)) {
            return false;
        }
    } else {
        out = ciphertext;
    }
    mixHash(ciphertext);
    return true;
}

void NoiseSession::split()
{
    QByteArray k1;
    QByteArray k2;
    hkdf2(m_ck, QByteArray(), k1, k2);

    CipherState c1{k1, 0, true};
    CipherState c2{k2, 0, true};
    if (m_role == Role::Initiator) {
        m_sendCipher = c1;
        m_recvCipher = c2;
    } else {
        m_sendCipher = c2;
        m_recvCipher = c1;
    }
    m_handshakeCipher = CipherState{};
}

QByteArray NoiseSession::formatNonce(uint64_t n) const
{
    QByteArray iv(12, '\0');
    if (m_suite == CipherSuite::ChaChaPoly) {
        // 4 zero bytes + 8-byte little-endian n
        for (int i = 0; i < 8; ++i) {
            iv[4 + i] = static_cast<char>((n >> (i * 8)) & 0xFF);
        }
    } else {
        // 4 zero bytes + 8-byte big-endian n
        for (int i = 0; i < 8; ++i) {
            iv[11 - i] = static_cast<char>((n >> (i * 8)) & 0xFF);
        }
    }
    return iv;
}

bool NoiseSession::aeadEncrypt(CipherState &cs,
                               const QByteArray &ad,
                               const QByteArray &pt,
                               QByteArray &ctOut,
                               QString *errorOut) const
{
    if (!cs.hasKey || cs.key.size() != kKeySize) {
        if (errorOut) {
            *errorOut = QCoreApplication::translate("ma::NoiseSession", "Missing AEAD encryption key");
        }
        return false;
    }
    if (cs.nonce == UINT64_MAX) {
        if (errorOut) {
            *errorOut = QCoreApplication::translate("ma::NoiseSession", "Noise nonce exhausted");
        }
        return false;
    }

    const EVP_CIPHER *cipher = (m_suite == CipherSuite::ChaChaPoly)
                                   ? EVP_chacha20_poly1305()
                                   : EVP_aes_256_gcm();
    EVP_CIPHER_CTX *ctx = EVP_CIPHER_CTX_new();
    if (!ctx) {
        return false;
    }

    const QByteArray iv = formatNonce(cs.nonce);
    ctOut.resize(pt.size() + kTagSize);
    int len = 0;
    int total = 0;
    bool ok = false;

    if (EVP_EncryptInit_ex(ctx, cipher, nullptr, nullptr, nullptr) == 1
        && EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_AEAD_SET_IVLEN, iv.size(), nullptr) == 1
        && EVP_EncryptInit_ex(ctx, nullptr, nullptr,
                              reinterpret_cast<const unsigned char *>(cs.key.constData()),
                              reinterpret_cast<const unsigned char *>(iv.constData())) == 1) {
        ok = true;
        if (!ad.isEmpty()) {
            ok = EVP_EncryptUpdate(ctx, nullptr, &len,
                                   reinterpret_cast<const unsigned char *>(ad.constData()),
                                   ad.size()) == 1;
        }
        if (ok && !pt.isEmpty()) {
            ok = EVP_EncryptUpdate(ctx,
                                   reinterpret_cast<unsigned char *>(ctOut.data()),
                                   &len,
                                   reinterpret_cast<const unsigned char *>(pt.constData()),
                                   pt.size()) == 1;
            total += len;
        }
        if (ok) {
            ok = EVP_EncryptFinal_ex(ctx,
                                     reinterpret_cast<unsigned char *>(ctOut.data()) + total,
                                     &len) == 1;
            total += len;
        }
        if (ok) {
            ok = EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_AEAD_GET_TAG, kTagSize,
                                     ctOut.data() + total) == 1;
        }
    }
    EVP_CIPHER_CTX_free(ctx);

    if (!ok) {
        ctOut.clear();
        if (errorOut) {
            *errorOut = QCoreApplication::translate("ma::NoiseSession", "AEAD encryption failed");
        }
        return false;
    }

    ctOut.resize(total + kTagSize);
    ++cs.nonce;
    return true;
}

bool NoiseSession::aeadDecrypt(CipherState &cs,
                               const QByteArray &ad,
                               const QByteArray &ct,
                               QByteArray &ptOut,
                               QString *errorOut) const
{
    if (!cs.hasKey || cs.key.size() != kKeySize || ct.size() < kTagSize) {
        if (errorOut) {
            *errorOut = QCoreApplication::translate("ma::NoiseSession", "Invalid AEAD decryption input");
        }
        return false;
    }
    if (cs.nonce == UINT64_MAX) {
        if (errorOut) {
            *errorOut = QCoreApplication::translate("ma::NoiseSession", "Noise nonce exhausted");
        }
        return false;
    }

    const int payloadLen = ct.size() - kTagSize;
    const unsigned char *tagPtr = reinterpret_cast<const unsigned char *>(ct.constData() + payloadLen);

    const EVP_CIPHER *cipher = (m_suite == CipherSuite::ChaChaPoly)
                                   ? EVP_chacha20_poly1305()
                                   : EVP_aes_256_gcm();
    EVP_CIPHER_CTX *ctx = EVP_CIPHER_CTX_new();
    if (!ctx) {
        return false;
    }

    const QByteArray iv = formatNonce(cs.nonce);
    ptOut.resize(payloadLen);
    int len = 0;
    int total = 0;
    bool ok = false;

    if (EVP_DecryptInit_ex(ctx, cipher, nullptr, nullptr, nullptr) == 1
        && EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_AEAD_SET_IVLEN, iv.size(), nullptr) == 1
        && EVP_DecryptInit_ex(ctx, nullptr, nullptr,
                              reinterpret_cast<const unsigned char *>(cs.key.constData()),
                              reinterpret_cast<const unsigned char *>(iv.constData())) == 1) {
        ok = true;
        if (!ad.isEmpty()) {
            ok = EVP_DecryptUpdate(ctx, nullptr, &len,
                                   reinterpret_cast<const unsigned char *>(ad.constData()),
                                   ad.size()) == 1;
        }
        if (ok && payloadLen > 0) {
            ok = EVP_DecryptUpdate(ctx,
                                   reinterpret_cast<unsigned char *>(ptOut.data()),
                                   &len,
                                   reinterpret_cast<const unsigned char *>(ct.constData()),
                                   payloadLen) == 1;
            total += len;
        }
        if (ok) {
            ok = EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_AEAD_SET_TAG, kTagSize,
                                     const_cast<unsigned char *>(tagPtr)) == 1;
        }
        if (ok) {
            ok = EVP_DecryptFinal_ex(ctx,
                                     reinterpret_cast<unsigned char *>(ptOut.data()) + total,
                                     &len) == 1;
            total += len;
        }
    }
    EVP_CIPHER_CTX_free(ctx);

    if (!ok) {
        ptOut.clear();
        if (errorOut) {
            *errorOut = QCoreApplication::translate("ma::NoiseSession", "AEAD authentication failed");
        }
        return false;
    }

    ptOut.resize(total);
    ++cs.nonce;
    return true;
}

bool NoiseSession::x25519Dh(const QByteArray &priv32, const QByteArray &pub32, QByteArray &sharedOut)
{
    if (priv32.size() != kKeySize || pub32.size() != kKeySize) {
        return false;
    }
    EVP_PKEY *privKey = EVP_PKEY_new_raw_private_key(
        EVP_PKEY_X25519, nullptr,
        reinterpret_cast<const unsigned char *>(priv32.constData()),
        static_cast<size_t>(priv32.size()));
    EVP_PKEY *pubKey = EVP_PKEY_new_raw_public_key(
        EVP_PKEY_X25519, nullptr,
        reinterpret_cast<const unsigned char *>(pub32.constData()),
        static_cast<size_t>(pub32.size()));

    bool ok = false;
    if (privKey && pubKey) {
        EVP_PKEY_CTX *ctx = EVP_PKEY_CTX_new(privKey, nullptr);
        if (ctx) {
            size_t outLen = kKeySize;
            sharedOut.resize(kKeySize);
            if (EVP_PKEY_derive_init(ctx) == 1
                && EVP_PKEY_derive_set_peer(ctx, pubKey) == 1
                && EVP_PKEY_derive(ctx, reinterpret_cast<unsigned char *>(sharedOut.data()), &outLen) == 1
                && outLen == kKeySize) {
                static const unsigned char kZeros[kKeySize] = {0};
                if (CRYPTO_memcmp(sharedOut.constData(), kZeros, kKeySize) != 0) {
                    ok = true;
                } else {
                    cleanseBytes(sharedOut);
                }
            }
            EVP_PKEY_CTX_free(ctx);
        }
    }
    if (privKey) {
        EVP_PKEY_free(privKey);
    }
    if (pubKey) {
        EVP_PKEY_free(pubKey);
    }
    return ok;
}

QByteArray NoiseSession::sha256(const QByteArray &data)
{
    return QCryptographicHash::hash(data, QCryptographicHash::Sha256);
}

QByteArray NoiseSession::hmacSha256(const QByteArray &key, const QByteArray &data)
{
    return QMessageAuthenticationCode::hash(data, key, QCryptographicHash::Sha256);
}

void NoiseSession::hkdf2(const QByteArray &ck, const QByteArray &ikm, QByteArray &out1, QByteArray &out2)
{
    const QByteArray tempKey = hmacSha256(ck, ikm);
    out1 = hmacSha256(tempKey, QByteArray(1, '\x01'));
    out2 = hmacSha256(tempKey, out1 + QByteArray(1, '\x02'));
}

void NoiseSession::hkdf3(const QByteArray &ck,
                         const QByteArray &ikm,
                         QByteArray &out1,
                         QByteArray &out2,
                         QByteArray &out3)
{
    const QByteArray tempKey = hmacSha256(ck, ikm);
    out1 = hmacSha256(tempKey, QByteArray(1, '\x01'));
    out2 = hmacSha256(tempKey, out1 + QByteArray(1, '\x02'));
    out3 = hmacSha256(tempKey, out2 + QByteArray(1, '\x03'));
}

} // namespace ma
