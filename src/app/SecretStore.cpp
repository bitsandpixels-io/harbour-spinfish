#include "app/SecretStore.h"

#include <Secrets/createcollectionrequest.h>
#include <Secrets/deletesecretrequest.h>
#include <Secrets/request.h>
#include <Secrets/result.h>
#include <Secrets/secret.h>
#include <Secrets/secretmanager.h>
#include <Secrets/storedsecretrequest.h>
#include <Secrets/storesecretrequest.h>

#include <QPointer>

namespace ma {

using Sailfish::Secrets::CreateCollectionRequest;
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
        }
        const QString errMsg = ok
                                   ? QString()
                                   : (res.errorMessage().isEmpty()
                                          ? tr("Failed to initialize Sailfish Secrets collection (%1)")
                                                .arg(static_cast<int>(res.errorCode()))
                                          : res.errorMessage());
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
        callback(false, res.errorMessage().isEmpty()
                            ? tr("Failed to store secret '%1' (%2)")
                                  .arg(key)
                                  .arg(static_cast<int>(res.errorCode()))
                            : res.errorMessage());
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
            callback(data, true, QString());
            return;
        }
        // Missing secret/collection on first launch isn't an error—just "logged out".
        if (res.errorCode() == Result::InvalidSecretError
            || res.errorCode() == Result::InvalidSecretIdentifierError
            || res.errorCode() == Result::InvalidCollectionError) {
            callback(QByteArray(), false, QString());
            return;
        }
        callback(QByteArray(), false, res.errorMessage().isEmpty()
                                          ? tr("Failed to load secret '%1' (%2)")
                                                .arg(key)
                                                .arg(static_cast<int>(res.errorCode()))
                                          : res.errorMessage());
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
            callback(true, QString());
            return;
        }
        callback(false, res.errorMessage().isEmpty()
                            ? tr("Failed to delete secret '%1' (%2)")
                                  .arg(key)
                                  .arg(static_cast<int>(res.errorCode()))
                            : res.errorMessage());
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
    QPointer<SecretStore> guard(this);
    deleteSecret(QString::fromLatin1(kKeyAccessToken), [guard, callback](bool ok, const QString &err) {
        if (!guard) {
            return;
        }
        if (!ok) {
            callback(false, err);
            return;
        }
        guard->deleteSecret(QString::fromLatin1(kKeyServerUrl), callback);
    });
}

} // namespace ma
