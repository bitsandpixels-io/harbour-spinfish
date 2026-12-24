#pragma once

#include <QHash>
#include <QHostAddress>
#include <QList>
#include <QNetworkInterface>
#include <QObject>
#include <QString>
#include <QTimer>
#include <QUdpSocket>
#include <QVariantList>

#include <memory>

namespace ma {

/**
 * @brief Zero-conf LAN mDNS discovery for Music Assistant and Sendspin servers.
 *
 * Queries PTR/SRV/TXT/A records for _mass._tcp.local and
 * _sendspin-server._tcp.local across all active non-loopback interfaces,
 * binding UDP 5353 with ShareAddress/ReuseAddressHint or falling back to an
 * ephemeral UDP socket with the QU (unicast-response) bit set.
 */
class MdnsDiscovery : public QObject
{
    Q_OBJECT
    Q_PROPERTY(bool scanning READ scanning NOTIFY scanningChanged)
    Q_PROPERTY(QVariantList servers READ servers NOTIFY serversChanged)

public:
    static constexpr int kMaxCachedRecords = 128;

    explicit MdnsDiscovery(QObject *parent = nullptr);
    ~MdnsDiscovery() override;

    bool scanning() const;
    QVariantList servers() const;

    /** @brief Clears cached records and starts a 6-second mDNS scan on UDP 5353 (or unicast fallback). */
    Q_INVOKABLE void startDiscovery();

    /** @brief Stops periodic mDNS queries and closes the UDP socket. */
    Q_INVOKABLE void stopDiscovery();

    /** @brief Parses a raw DNS-SD response packet (exposed for unit tests). */
    void processDatagram(const QByteArray &packet);

    /** @brief Rejects off-LAN/spoofed mDNS packets by checking private ranges and interface subnets. */
    static bool isSenderOnLocalSubnet(const QHostAddress &sender);

signals:
    void scanningChanged();
    void serversChanged();

private slots:
    void onReadyRead();
    void onQueryTimer();
    void onStopTimer();

private:
    struct ServiceRecord {
        QString instanceName;
        QString serviceType;
        QString displayName;
        QString targetHost;
        quint16 port = 0;
        QString baseUrl;
        QString serverId;
        QString version;
        QString ipv4;
    };

    void sendQueries(bool unicastResponse);
    void sendDatagramToAllInterfaces(const QByteArray &pkt);
    QByteArray buildPtrQuery(const QString &serviceName, bool unicastResponse) const;
    QByteArray buildHostQuery(const QString &hostName, quint16 qtype, bool unicastResponse) const;
    void parsePacket(const QByteArray &packet);
    static bool readDnsName(const QByteArray &packet, int &offset, QString &outName);
    bool isRelevantInstanceName(const QString &rrLower) const;
    static bool isValidLanBaseUrl(const QString &rawUrl, const ServiceRecord &rec);
    void rebuildServerList();

    std::unique_ptr<QUdpSocket> m_socket;
    QList<QNetworkInterface> m_multicastInterfaces;
    QTimer m_queryTimer;
    QTimer m_stopTimer;
    bool m_scanning = false;
    bool m_unicastFallback = false;
    int m_queryTick = 0;
    QHash<QString, ServiceRecord> m_servicesByInstance;
    QHash<QString, QString> m_hostToIpv4;
    QVariantList m_servers;
};

} // namespace ma
