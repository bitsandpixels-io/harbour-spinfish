#pragma once

#include <QByteArray>
#include <QList>
#include <QObject>
#include <QString>

#include <functional>
#include <memory>

namespace Sailfish {
namespace Secrets {
class SecretManager;
}
}

namespace ma {

/**
 * @brief Encrypted credential and key store backed by Sailfish.Secrets.
 *
 * Stores the Music Assistant server URL, access token, and Sendspin
 * cryptographic material inside the "HarbourSpinfish" collection.
 *
 * Note: Sailfish's default SQLCipher storage plugin requires collection names
 * to be at most 31 characters and contain only ASCII alphanumeric characters.
 */
class SecretStore : public QObject
{
    Q_OBJECT

public:
    static constexpr const char *kCollectionName = "HarbourSpinfish";
    static constexpr const char *kKeyServerUrl = "ma_server_url";
    static constexpr const char *kKeyAccessToken = "ma_access_token";
    static constexpr const char *kKeySendspinPriv = "sendspin_x25519_priv";
    static constexpr const char *kKeySendspinPub = "sendspin_x25519_pub";
    static constexpr const char *kKeySendspinRemotePub = "sendspin_remote_pub";
    static constexpr const char *kKeySendspinPsk = "sendspin_psk";

    using BoolCallback = std::function<void(bool ok, const QString &error)>;
    using ReadCallback = std::function<void(const QByteArray &value, bool found, const QString &error)>;
    using CredentialsCallback = std::function<void(const QString &serverUrl, const QString &token, const QString &error)>;

    explicit SecretStore(QObject *parent = nullptr);
    ~SecretStore() override;

    /** @brief Loads the saved server URL and MA access token sequentially. */
    void loadCredentials(CredentialsCallback callback);

    /** @brief Persists server URL and MA access token into Sailfish Secrets. */
    void saveCredentials(const QString &serverUrl, const QString &token, BoolCallback callback);

    /** @brief Deletes saved server URL and MA access token on logout. */
    void clearCredentials(BoolCallback callback);

    /** @brief Deletes all stored secrets and the Sailfish Secrets collection. */
    void clearAllSecrets(BoolCallback callback);

    /** @brief Ensures the collection exists and stores an encrypted binary secret (overwriting if needed). */
    void storeSecret(const QString &key, const QByteArray &value, BoolCallback callback);

    /** @brief Reads an encrypted secret; missing secrets return (empty, false, no error). */
    void loadSecret(const QString &key, ReadCallback callback);

    /** @brief Removes a secret if present (treating missing secrets as success). */
    void deleteSecret(const QString &key, BoolCallback callback);

private:
    void ensureCollection(BoolCallback callback);
    void storeSecretInternal(const QString &key, const QByteArray &value, bool retryAfterDelete, BoolCallback callback);
    void deleteKnownKeys(BoolCallback callback);
    QString storagePluginName() const;

    std::unique_ptr<Sailfish::Secrets::SecretManager> m_manager;
    bool m_collectionReady = false;
    bool m_creatingCollection = false;
    QList<BoolCallback> m_pendingCollectionCallbacks;
};

} // namespace ma
