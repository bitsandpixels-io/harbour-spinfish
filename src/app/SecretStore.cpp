#include "app/SecretStore.h"

#include "app/DebugLog.h"

#include <Secrets/createcollectionrequest.h>
#include <Secrets/deletecollectionrequest.h>
#include <Secrets/deletesecretrequest.h>
#include <Secrets/request.h>
#include <Secrets/result.h>
#include <Secrets/secret.h>
#include <Secrets/secretmanager.h>
#include <Secrets/storedsecretrequest.h>
#include <Secrets/storesecretrequest.h>

#include <QPointer>
#include <QStringList>

namespace ma {

using Sailfish::Secrets::CreateCollectionRequest;
using Sailfish::Secrets::DeleteCollectionRequest;
using Sailfish::Secrets::DeleteSecretRequest;
using Sailfish::Secrets::Request;
using Sailfish::Secrets::Result;
using Sailfish::Secrets::Secret;
using Sailfish::Secrets::SecretManager;
using Sailfish::Secrets::StoredSecretRequest;
using Sailfish::Secrets::StoreSecretRequest;

SecretStore::SecretStore(QObject *parent)
    : QObject(parent)
    , m_manager(new SecretManager(this))
{
}

SecretStore::~SecretStore() = default;

QString SecretStore::storagePluginName() const
{
    return SecretManager::DefaultEncryptedStoragePluginName;
}

void SecretStore::ensureCollection(BoolCallback callback)
{
    if (m_collectionReady) {
        callback(true, QString());
        return;
    }

    // Coalesce concurrent callers (e.g., Sendspin saving 4 direct keys at once)
    // so we only issue a single CreateCollectionRequest to sailfishsecretsd.
    m_pendingCollectionCallbacks.append(std::move(callback));
    if (m_creatingCollection) {
        return;
    }
    m_creatingCollection = true;

    auto *req = new CreateCollectionRequest(this);
    req->setManager(m_manager.get());
    req->setCollectionLockType(CreateCollectionRequest::DeviceLock);
    req->setCollectionName(QString::fromLatin1(kCollectionName));
    req->setStoragePluginName(storagePluginName());
    req->setEncryptionPluginName(storagePluginName());
    req->setAuthenticationPluginName(SecretManager::DefaultAuthenticationPluginName);
    req->setDeviceLockUnlockSemantic(SecretManager::DeviceLockKeepUnlocked);
    req->setAccessControlMode(SecretManager::OwnerOnlyMode);
    req->setUserInteractionMode(SecretManager::SystemInteraction);

    QPointer<SecretStore> guard(this);
    connect(req, &Request::statusChanged, this, [guard, req]() {
        if (req->status() != Request::Finished) {
            return;
        }
        const Result res = req->result();
        req->deleteLater();
        if (!guard) {
            return;
        }
        guard->m_creatingCollection = false;
        const bool ok = (res.code() == Result::Succeeded
                         || res.errorCode() == Result::CollectionAlreadyExistsError);
        if (ok) {
            guard->m_collectionReady = true;
            qCDebug(lcSpinfishSecrets) << "Collection ready:" << kCollectionName;
        }
        const QString errMsg = ok
                                   ? QString()
                                   : (res.errorMessage().isEmpty()
                                          ? tr("Failed to initialize Sailfish Secrets collection (%1)")
                                                .arg(static_cast<int>(res.errorCode()))
                                          : res.errorMessage());
        if (!ok) {
            qCDebug(lcSpinfishSecrets) << "Collection init failed:" << errMsg;
        }
        const QList<BoolCallback> callbacks = guard->m_pendingCollectionCallbacks;
        guard->m_pendingCollectionCallbacks.clear();
        for (const BoolCallback &cb : callbacks) {
            if (cb) {
                cb(ok, errMsg);
            }
        }
    });
    req->startRequest();
}

void SecretStore::storeSecret(const QString &key, const QByteArray &value, BoolCallback callback)
{
    QPointer<SecretStore> guard(this);
    ensureCollection([guard, key, value, callback](bool ok, const QString &error) {
        if (!guard) {
            return;
        }
        if (!ok) {
            callback(false, error);
            return;
        }
        guard->storeSecretInternal(key, value, true, callback);
    });
}

void SecretStore::storeSecretInternal(const QString &key,
                                      const QByteArray &value,
                                      bool retryAfterDelete,
                                      BoolCallback callback)
{
    Secret secret(key, QString::fromLatin1(kCollectionName), storagePluginName());
    secret.setType(Secret::TypeBlob);
    secret.setData(value);

    auto *req = new StoreSecretRequest(this);
    req->setManager(m_manager.get());
    req->setSecretStorageType(StoreSecretRequest::CollectionSecret);
    req->setSecret(secret);
    req->setUserInteractionMode(SecretManager::SystemInteraction);

    QPointer<SecretStore> guard(this);
    connect(req, &Request::statusChanged, this,
            [guard, req, key, value, retryAfterDelete, callback]() {
        if (req->status() != Request::Finished) {
            return;
        }
        const Result res = req->result();
        req->deleteLater();
        if (!guard) {
            return;
        }
        if (res.code() == Result::Succeeded) {
            qCDebug(lcSpinfishSecrets) << "Stored secret key:" << key << "bytes:" << value.size();
            callback(true, QString());
            return;
        }
        // Sailfish Secrets refuses to overwrite an existing key in-place, so
        // delete-then-recreate is the canonical "upsert" dance here.
        if (retryAfterDelete && res.errorCode() == Result::SecretAlreadyExistsError) {
            guard->deleteSecret(key, [guard, key, value, callback](bool delOk, const QString &delErr) {
                if (!guard) {
                    return;
                }
                if (!delOk) {
                    callback(false, delErr);
                    return;
                }
                guard->storeSecretInternal(key, value, false, callback);
            });
            return;
        }
        const QString errMsg = res.errorMessage().isEmpty()
                                   ? tr("Failed to store secret '%1' (%2)")
                                         .arg(key)
                                         .arg(static_cast<int>(res.errorCode()))
                                   : res.errorMessage();
        qCDebug(lcSpinfishSecrets) << "Failed to store secret key:" << key << errMsg;
        callback(false, errMsg);
    });
    req->startRequest();
}

void SecretStore::loadSecret(const QString &key, ReadCallback callback)
{
    auto *req = new StoredSecretRequest(this);
    req->setManager(m_manager.get());
    req->setIdentifier(Secret::Identifier(key, QString::fromLatin1(kCollectionName), storagePluginName()));
    req->setUserInteractionMode(SecretManager::SystemInteraction);

    QPointer<SecretStore> guard(this);
    connect(req, &Request::statusChanged, this, [guard, req, key, callback]() {
        if (req->status() != Request::Finished) {
            return;
        }
        const Result res = req->result();
        const QByteArray data = req->secret().data();
        req->deleteLater();
        if (!guard) {
            return;
        }
        if (res.code() == Result::Succeeded) {
            qCDebug(lcSpinfishSecrets) << "Loaded secret key:" << key << "bytes:" << data.size();
            callback(data, true, QString());
            return;
        }
        // Missing secret/collection on first launch isn't an error—just "logged out".
        if (res.errorCode() == Result::InvalidSecretError
            || res.errorCode() == Result::InvalidSecretIdentifierError
            || res.errorCode() == Result::InvalidCollectionError) {
            qCDebug(lcSpinfishSecrets) << "Secret key not present:" << key;
            callback(QByteArray(), false, QString());
            return;
        }
        const QString errMsg = res.errorMessage().isEmpty()
                                   ? tr("Failed to load secret '%1' (%2)")
                                         .arg(key)
                                         .arg(static_cast<int>(res.errorCode()))
                                   : res.errorMessage();
        qCDebug(lcSpinfishSecrets) << "Failed to load secret key:" << key << errMsg;
        callback(QByteArray(), false, errMsg);
    });
    req->startRequest();
}

void SecretStore::deleteSecret(const QString &key, BoolCallback callback)
{
    auto *req = new DeleteSecretRequest(this);
    req->setManager(m_manager.get());
    req->setIdentifier(Secret::Identifier(key, QString::fromLatin1(kCollectionName), storagePluginName()));
    req->setUserInteractionMode(SecretManager::SystemInteraction);

    QPointer<SecretStore> guard(this);
    connect(req, &Request::statusChanged, this, [guard, req, key, callback]() {
        if (req->status() != Request::Finished) {
            return;
        }
        const Result res = req->result();
        req->deleteLater();
        if (!guard) {
            return;
        }
        if (res.code() == Result::Succeeded
            || res.errorCode() == Result::InvalidSecretError
            || res.errorCode() == Result::InvalidSecretIdentifierError
            || res.errorCode() == Result::InvalidCollectionError) {
            qCDebug(lcSpinfishSecrets) << "Deleted secret key:" << key;
            callback(true, QString());
            return;
        }
        const QString errMsg = res.errorMessage().isEmpty()
                                   ? tr("Failed to delete secret '%1' (%2)")
                                         .arg(key)
                                         .arg(static_cast<int>(res.errorCode()))
                                   : res.errorMessage();
        qCDebug(lcSpinfishSecrets) << "Failed to delete secret key:" << key << errMsg;
        callback(false, errMsg);
    });
    req->startRequest();
}

void SecretStore::loadCredentials(CredentialsCallback callback)
{
    QPointer<SecretStore> guard(this);
    loadSecret(QString::fromLatin1(kKeyServerUrl),
               [guard, callback](const QByteArray &urlBytes, bool urlFound, const QString &urlErr) {
        if (!guard) {
            return;
        }
        if (!urlErr.isEmpty()) {
            callback(QString(), QString(), urlErr);
            return;
        }
        const QString serverUrl = urlFound ? QString::fromUtf8(urlBytes) : QString();
        guard->loadSecret(QString::fromLatin1(kKeyAccessToken),
                          [serverUrl, callback](const QByteArray &tokBytes, bool tokFound, const QString &tokErr) {
            if (!tokErr.isEmpty()) {
                callback(serverUrl, QString(), tokErr);
                return;
            }
            const QString token = tokFound ? QString::fromUtf8(tokBytes) : QString();
            callback(serverUrl, token, QString());
        });
    });
}

void SecretStore::saveCredentials(const QString &serverUrl, const QString &token, BoolCallback callback)
{
    QPointer<SecretStore> guard(this);
    storeSecret(QString::fromLatin1(kKeyServerUrl), serverUrl.toUtf8(),
                [guard, token, callback](bool ok, const QString &err) {
        if (!guard) {
            return;
        }
        if (!ok) {
            callback(false, err);
            return;
        }
        guard->storeSecret(QString::fromLatin1(kKeyAccessToken), token.toUtf8(), callback);
    });
}

void SecretStore::clearCredentials(BoolCallback callback)
{
    qCInfo(lcSpinfishSecrets) << "Clearing stored MA credentials";
    QPointer<SecretStore> guard(this);
    deleteSecret(QString::fromLatin1(kKeyAccessToken), [guard, callback](bool ok, const QString &err) {
        if (!guard) {
            return;
        }
        if (!ok) {
            if (callback) {
                callback(false, err);
            }
            return;
        }
        guard->deleteSecret(QString::fromLatin1(kKeyServerUrl), callback);
    });
}

void SecretStore::deleteKnownKeys(BoolCallback callback)
{
    const QStringList keys = {
        QString::fromLatin1(kKeyAccessToken),
        QString::fromLatin1(kKeyServerUrl),
        QString::fromLatin1(kKeySendspinPriv),
        QString::fromLatin1(kKeySendspinPub),
        QString::fromLatin1(kKeySendspinRemotePub),
        QString::fromLatin1(kKeySendspinPsk)
    };
    struct State {
        int remaining = 0;
        bool allOk = true;
        QString firstError;
    };
    auto state = std::make_shared<State>();
    state->remaining = keys.size();
    for (const QString &key : keys) {
        deleteSecret(key, [state, callback](bool ok, const QString &err) {
            if (!ok) {
                state->allOk = false;
                if (state->firstError.isEmpty()) {
                    state->firstError = err;
                }
            }
            if (--state->remaining == 0 && callback) {
                callback(state->allOk, state->firstError);
            }
        });
    }
}

void SecretStore::clearAllSecrets(BoolCallback callback)
{
    qCInfo(lcSpinfishSecrets) << "Clearing all stored secrets in collection" << kCollectionName;
    auto runDelete = [this, callback]() {
        m_collectionReady = false;

        auto *req = new DeleteCollectionRequest(this);
        req->setManager(m_manager.get());
        req->setCollectionName(QString::fromLatin1(kCollectionName));
        req->setStoragePluginName(storagePluginName());
        req->setUserInteractionMode(SecretManager::SystemInteraction);

        QPointer<SecretStore> guard(this);
        connect(req, &Request::statusChanged, this, [guard, req, callback]() {
            if (req->status() != Request::Finished) {
                return;
            }
            const Result res = req->result();
            req->deleteLater();
            if (!guard) {
                return;
            }
            const bool deleted = (res.code() == Result::Succeeded
                                  || res.errorCode() == Result::InvalidCollectionError);
            if (deleted) {
                guard->m_collectionReady = false;
                qCInfo(lcSpinfishSecrets) << "Cleared Sailfish Secrets collection" << kCollectionName;
                if (callback) {
                    callback(true, QString());
                }
                return;
            }
            // Fall back to deleting individual known keys if collection removal failed.
            qCDebug(lcSpinfishSecrets) << "Collection delete returned" << static_cast<int>(res.errorCode())
                                       << "- falling back to deleting individual keys";
            guard->deleteKnownKeys([guard, callback](bool keysOk, const QString &keysErr) {
                if (guard && keysOk) {
                    guard->m_collectionReady = false;
                }
                if (callback) {
                    callback(keysOk, keysErr);
                }
            });
        });
        req->startRequest();
    };

    if (m_creatingCollection) {
        QPointer<SecretStore> guard(this);
        m_pendingCollectionCallbacks.append([guard, runDelete](bool, const QString &) {
            if (guard) {
                runDelete();
            }
        });
        return;
    }
    runDelete();
}

} // namespace ma
