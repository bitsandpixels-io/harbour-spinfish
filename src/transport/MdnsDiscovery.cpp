#include "transport/MdnsDiscovery.h"

#include <QNetworkInterface>
#include <QSet>
#include <QUrl>
#include <QVariantMap>

#include <algorithm>
#include <vector>

namespace ma {

namespace {
const QHostAddress kMdnsMulticastAddr(QStringLiteral("224.0.0.251"));
constexpr quint16 kMdnsPort = 5353;
constexpr quint16 kDnsTypeA = 1;
constexpr quint16 kDnsTypePtr = 12;
constexpr quint16 kDnsTypeTxt = 16;
constexpr quint16 kDnsTypeSrv = 33;
constexpr quint16 kDnsClassIn = 1;
constexpr quint16 kDnsQuBit = 0x8000;

constexpr auto kMassService = "_mass._tcp.local";
constexpr auto kSendspinService = "_sendspin-server._tcp.local";

quint16 readU16(const QByteArray &buf, int offset)
{
    return (static_cast<quint8>(buf.at(offset)) << 8)
           | static_cast<quint8>(buf.at(offset + 1));
}

quint32 readU32(const QByteArray &buf, int offset)
{
    return (static_cast<quint32>(static_cast<quint8>(buf.at(offset))) << 24)
           | (static_cast<quint32>(static_cast<quint8>(buf.at(offset + 1))) << 16)
           | (static_cast<quint32>(static_cast<quint8>(buf.at(offset + 2))) << 8)
           | static_cast<quint32>(static_cast<quint8>(buf.at(offset + 3)));
}

void writeU16(QByteArray &buf, quint16 v)
{
    buf.append(static_cast<char>((v >> 8) & 0xFF));
    buf.append(static_cast<char>(v & 0xFF));
}

QByteArray encodeDnsName(const QString &name)
{
    QByteArray out;
    const QStringList labels = name.split(QLatin1Char('.'), QString::SkipEmptyParts);
    for (const QString &label : labels) {
        const QByteArray utf8 = label.toUtf8();
        if (utf8.isEmpty() || utf8.size() > 63) {
            continue;
        }
        out.append(static_cast<char>(utf8.size()));
        out.append(utf8);
    }
    out.append('\0');
    return out;
}

bool isPrivateOrLocalAddress(const QHostAddress &addr)
{
    if (addr.isNull()) {
        return false;
    }
    bool ok = false;
    const quint32 ipv4 = addr.toIPv4Address(&ok);
    const QHostAddress normalized = ok ? QHostAddress(ipv4) : addr;
    if (normalized.isLoopback()) {
        return true;
    }
    if (normalized.protocol() == QAbstractSocket::IPv4Protocol) {
        const quint32 ip = normalized.toIPv4Address();
        if ((ip & 0xFF000000U) == 0x0A000000U) return true; // 10.0.0.0/8
        if ((ip & 0xFFF00000U) == 0xAC100000U) return true; // 172.16.0.0/12
        if ((ip & 0xFFFF0000U) == 0xC0A80000U) return true; // 192.168.0.0/16
        if ((ip & 0xFFFF0000U) == 0xA9FE0000U) return true; // 169.254.0.0/16
    } else if (normalized.protocol() == QAbstractSocket::IPv6Protocol) {
        const Q_IPV6ADDR b = normalized.toIPv6Address();
        if ((b[0] & 0xFE) == 0xFC) return true; // fc00::/7
        if (b[0] == 0xFE && (b[1] & 0xC0) == 0x80) return true; // fe80::/10
    }
    return false;
}

bool isPrivateOrLocalHost(const QString &host)
{
    const QString lower = host.trimmed().toLower();
    if (lower.isEmpty()) {
        return false;
    }
    if (lower == QLatin1String("localhost") || lower.endsWith(QLatin1String(".local"))) {
        return true;
    }
    return isPrivateOrLocalAddress(QHostAddress(lower));
}
} // namespace

MdnsDiscovery::MdnsDiscovery(QObject *parent)
    : QObject(parent)
{
    m_queryTimer.setInterval(1200);
    connect(&m_queryTimer, &QTimer::timeout, this, &MdnsDiscovery::onQueryTimer);

    m_stopTimer.setSingleShot(true);
    m_stopTimer.setInterval(6000);
    connect(&m_stopTimer, &QTimer::timeout, this, &MdnsDiscovery::onStopTimer);
}

MdnsDiscovery::~MdnsDiscovery()
{
    stopDiscovery();
}

bool MdnsDiscovery::scanning() const
{
    return m_scanning;
}

QVariantList MdnsDiscovery::servers() const
{
    return m_servers;
}

void MdnsDiscovery::startDiscovery()
{
    stopDiscovery();

    m_servicesByInstance.clear();
    m_hostToIpv4.clear();
    m_servers.clear();
    emit serversChanged();

    m_socket.reset(new QUdpSocket(this));
    connect(m_socket.get(), &QUdpSocket::readyRead, this, &MdnsDiscovery::onReadyRead);

    m_unicastFallback = false;
    m_queryTick = 0;
    // Prefer binding UDP 5353 with ShareAddress so we play nicely with avahi-daemon;
    // if Sailjail or port contention blocks 5353, fall back to an ephemeral port + QU bit.
    bool bound = m_socket->bind(QHostAddress::AnyIPv4,
                                kMdnsPort,
                                QUdpSocket::ShareAddress | QUdpSocket::ReuseAddressHint);
    if (bound) {
        const QList<QNetworkInterface> ifaces = QNetworkInterface::allInterfaces();
        for (const QNetworkInterface &iface : ifaces) {
            const QNetworkInterface::InterfaceFlags flags = iface.flags();
            if (!flags.testFlag(QNetworkInterface::IsUp)
                || !flags.testFlag(QNetworkInterface::IsRunning)
                || flags.testFlag(QNetworkInterface::IsLoopBack)
                || !flags.testFlag(QNetworkInterface::CanMulticast)) {
                continue;
            }
            bool hasIpv4 = false;
            const QList<QNetworkAddressEntry> entries = iface.addressEntries();
            for (const QNetworkAddressEntry &entry : entries) {
                if (entry.ip().protocol() == QAbstractSocket::IPv4Protocol) {
                    hasIpv4 = true;
                    break;
                }
            }
            if (hasIpv4) {
                m_socket->joinMulticastGroup(kMdnsMulticastAddr, iface);
            }
        }
    } else {
        m_unicastFallback = true;
        bound = m_socket->bind(QHostAddress(QHostAddress::AnyIPv4), quint16(0));
    }

    if (!bound) {
        m_socket.reset();
        return;
    }

    m_scanning = true;
    emit scanningChanged();

    sendQueries(m_unicastFallback);
    m_queryTimer.start();
    m_stopTimer.start();
}

void MdnsDiscovery::stopDiscovery()
{
    m_queryTimer.stop();
    m_stopTimer.stop();
    if (m_socket) {
        m_socket->close();
        m_socket.reset();
    }
    if (m_scanning) {
        m_scanning = false;
        emit scanningChanged();
    }
}

void MdnsDiscovery::onQueryTimer()
{
    if (!m_socket || !m_scanning) {
        return;
    }
    ++m_queryTick;
    // Alternate QU queries when no servers have responded yet so responders can
    // reply via unicast even when multicast delivery to the client is blocked.
    const bool useUnicast = m_unicastFallback || (m_servers.isEmpty() && (m_queryTick % 2) == 1);
    sendQueries(useUnicast);
}

void MdnsDiscovery::onStopTimer()
{
    stopDiscovery();
}

void MdnsDiscovery::sendQueries(bool unicastResponse)
{
    if (!m_socket) {
        return;
    }
    const QByteArray massQuery = buildPtrQuery(QString::fromLatin1(kMassService), unicastResponse);
    const QByteArray sendspinQuery = buildPtrQuery(QString::fromLatin1(kSendspinService), unicastResponse);

    sendDatagramToAllInterfaces(massQuery);
    sendDatagramToAllInterfaces(sendspinQuery);
}

void MdnsDiscovery::sendDatagramToAllInterfaces(const QByteArray &pkt)
{
    if (!m_socket || pkt.isEmpty()) {
        return;
    }
    bool sentOnInterface = false;
    const QList<QNetworkInterface> ifaces = QNetworkInterface::allInterfaces();
    for (const QNetworkInterface &iface : ifaces) {
        const QNetworkInterface::InterfaceFlags flags = iface.flags();
        if (!flags.testFlag(QNetworkInterface::IsUp)
            || !flags.testFlag(QNetworkInterface::IsRunning)
            || flags.testFlag(QNetworkInterface::IsLoopBack)
            || !flags.testFlag(QNetworkInterface::CanMulticast)) {
            continue;
        }
        bool hasIpv4 = false;
        const QList<QNetworkAddressEntry> entries = iface.addressEntries();
        for (const QNetworkAddressEntry &entry : entries) {
            if (entry.ip().protocol() == QAbstractSocket::IPv4Protocol) {
                hasIpv4 = true;
                break;
            }
        }
        if (!hasIpv4) {
            continue;
        }
        m_socket->setMulticastInterface(iface);
        m_socket->writeDatagram(pkt, kMdnsMulticastAddr, kMdnsPort);
        sentOnInterface = true;
    }

    if (!sentOnInterface) {
        m_socket->writeDatagram(pkt, kMdnsMulticastAddr, kMdnsPort);
    }
}

QByteArray MdnsDiscovery::buildPtrQuery(const QString &serviceName, bool unicastResponse) const
{
    return buildHostQuery(serviceName, kDnsTypePtr, unicastResponse);
}

QByteArray MdnsDiscovery::buildHostQuery(const QString &hostName,
                                         quint16 qtype,
                                         bool unicastResponse) const
{
    QByteArray pkt;
    pkt.reserve(64);
    writeU16(pkt, 0); // ID
    writeU16(pkt, 0); // Flags
    writeU16(pkt, 1); // QDCOUNT
    writeU16(pkt, 0); // ANCOUNT
    writeU16(pkt, 0); // NSCOUNT
    writeU16(pkt, 0); // ARCOUNT
    pkt.append(encodeDnsName(hostName));
    writeU16(pkt, qtype);
    writeU16(pkt, unicastResponse ? (kDnsClassIn | kDnsQuBit) : kDnsClassIn);
    return pkt;
}

void MdnsDiscovery::processDatagram(const QByteArray &packet)
{
    parsePacket(packet);
}

bool MdnsDiscovery::isSenderOnLocalSubnet(const QHostAddress &sender)
{
    if (sender.isNull()) {
        return false;
    }
    bool ok = false;
    const quint32 ipv4 = sender.toIPv4Address(&ok);
    const QHostAddress normalized = ok ? QHostAddress(ipv4) : sender;
    if (isPrivateOrLocalAddress(normalized)) {
        return true;
    }
    const QList<QNetworkInterface> ifaces = QNetworkInterface::allInterfaces();
    for (const QNetworkInterface &iface : ifaces) {
        const QNetworkInterface::InterfaceFlags flags = iface.flags();
        if (!flags.testFlag(QNetworkInterface::IsUp)
            || !flags.testFlag(QNetworkInterface::IsRunning)) {
            continue;
        }
        const QList<QNetworkAddressEntry> entries = iface.addressEntries();
        for (const QNetworkAddressEntry &entry : entries) {
            if (entry.ip().protocol() != normalized.protocol()) {
                continue;
            }
            const int prefix = entry.prefixLength();
            if (prefix > 0 && normalized.isInSubnet(entry.ip(), prefix)) {
                return true;
            }
        }
    }
    return false;
}

bool MdnsDiscovery::isRelevantInstanceName(const QString &rrLower) const
{
    if (m_servicesByInstance.contains(rrLower)) {
        return true;
    }
    static const QString massSuffix = QStringLiteral(".") + QLatin1String(kMassService);
    static const QString sendspinSuffix = QStringLiteral(".") + QLatin1String(kSendspinService);
    return rrLower.endsWith(massSuffix) || rrLower.endsWith(sendspinSuffix);
}

bool MdnsDiscovery::isValidLanBaseUrl(const QString &rawUrl, const ServiceRecord &rec)
{
    const QUrl url(rawUrl.trimmed());
    if (!url.isValid() || !url.userInfo().isEmpty() || url.host().isEmpty()) {
        return false;
    }
    const QString scheme = url.scheme().toLower();
    if (scheme != QLatin1String("http") && scheme != QLatin1String("https")) {
        return false;
    }
    const QString urlHost = url.host().toLower();
    if (!rec.ipv4.isEmpty() && urlHost == rec.ipv4.toLower()) {
        return true;
    }
    if (!rec.targetHost.isEmpty() && urlHost == rec.targetHost.toLower()) {
        return true;
    }
    return isPrivateOrLocalHost(urlHost);
}

void MdnsDiscovery::onReadyRead()
{
    while (m_socket && m_socket->hasPendingDatagrams()) {
        QByteArray datagram;
        datagram.resize(static_cast<int>(m_socket->pendingDatagramSize()));
        QHostAddress senderAddr;
        quint16 senderPort = 0;
        const qint64 readLen = m_socket->readDatagram(datagram.data(), datagram.size(),
                                                      &senderAddr, &senderPort);
        Q_UNUSED(senderPort)
        if (readLen <= 0 || !isSenderOnLocalSubnet(senderAddr)) {
            continue;
        }
        datagram.truncate(static_cast<int>(readLen));
        parsePacket(datagram);
    }
}

bool MdnsDiscovery::readDnsName(const QByteArray &packet, int &offset, QString &outName)
{
    QStringList labels;
    int pos = offset;
    int endOffset = -1;
    int jumps = 0;

    while (pos < packet.size()) {
        const quint8 len = static_cast<quint8>(packet.at(pos));
        if (len == 0) {
            if (endOffset < 0) {
                endOffset = pos + 1;
            }
            offset = endOffset;
            outName = labels.join(QLatin1Char('.'));
            return true;
        }
        if ((len & 0xC0) == 0xC0) {
            // DNS compression pointer (RFC 1035): cap pointer hops at 16 so a
            // malicious/corrupt pointer loop can't spin the UI thread forever.
            if (pos + 1 >= packet.size() || ++jumps > 16) {
                return false;
            }
            const int ptr = ((len & 0x3F) << 8) | static_cast<quint8>(packet.at(pos + 1));
            if (ptr >= packet.size()) {
                return false;
            }
            if (endOffset < 0) {
                endOffset = pos + 2;
            }
            pos = ptr;
            continue;
        }
        if ((len & 0xC0) != 0) {
            return false;
        }
        ++pos;
        if (pos + len > packet.size()) {
            return false;
        }
        labels.append(QString::fromUtf8(packet.constData() + pos, len));
        pos += len;
    }
    return false;
}

void MdnsDiscovery::parsePacket(const QByteArray &packet)
{
    if (packet.size() < 12) {
        return;
    }
    const quint16 flags = readU16(packet, 2);
    if ((flags & 0x8000) == 0) {
        // Ignore queries, process responses only.
        return;
    }
    const quint16 qdCount = readU16(packet, 4);
    const quint16 anCount = readU16(packet, 6);
    const quint16 nsCount = readU16(packet, 8);
    const quint16 arCount = readU16(packet, 10);

    int offset = 12;
    for (quint16 i = 0; i < qdCount; ++i) {
        QString qname;
        if (!readDnsName(packet, offset, qname) || offset + 4 > packet.size()) {
            return;
        }
        offset += 4;
    }

    const int totalRr = static_cast<int>(anCount) + nsCount + arCount;
    bool changed = false;

    for (int i = 0; i < totalRr; ++i) {
        QString rrName;
        if (!readDnsName(packet, offset, rrName) || offset + 10 > packet.size()) {
            break;
        }
        const quint16 rtype = readU16(packet, offset);
        const quint16 rdLength = readU16(packet, offset + 8);
        Q_UNUSED(readU32(packet, offset + 4));
        offset += 10;
        if (offset + rdLength > packet.size()) {
            break;
        }
        const int rdataEnd = offset + rdLength;
        const QString rrLower = rrName.toLower();

        if (rtype == kDnsTypePtr) {
            if (rrLower == QLatin1String(kMassService)
                || rrLower == QLatin1String(kSendspinService)) {
                int ptrOff = offset;
                QString instance;
                if (readDnsName(packet, ptrOff, instance) && !instance.isEmpty()) {
                    const QString key = instance.toLower();
                    if (!m_servicesByInstance.contains(key)
                        && m_servicesByInstance.size() >= kMaxCachedRecords) {
                        offset = rdataEnd;
                        continue;
                    }
                    ServiceRecord &rec = m_servicesByInstance[key];
                    rec.instanceName = instance;
                    rec.serviceType = rrLower;
                    if (rec.displayName.isEmpty()) {
                        const int dotIdx = instance.indexOf(QLatin1Char('.'));
                        rec.displayName = dotIdx > 0 ? instance.left(dotIdx) : instance;
                    }
                    changed = true;
                }
            }
        } else if (rtype == kDnsTypeSrv && rdLength >= 6) {
            const quint16 port = readU16(packet, offset + 4);
            int srvOff = offset + 6;
            QString target;
            if (isRelevantInstanceName(rrLower) && readDnsName(packet, srvOff, target)) {
                const QString key = rrLower;
                if (!m_servicesByInstance.contains(key)
                    && m_servicesByInstance.size() >= kMaxCachedRecords) {
                    offset = rdataEnd;
                    continue;
                }
                ServiceRecord &rec = m_servicesByInstance[key];
                if (rec.instanceName.isEmpty()) {
                    rec.instanceName = rrName;
                }
                if (rec.serviceType.isEmpty()) {
                    if (rrLower.contains(QLatin1String(kMassService))) {
                        rec.serviceType = QString::fromLatin1(kMassService);
                    } else if (rrLower.contains(QLatin1String(kSendspinService))) {
                        rec.serviceType = QString::fromLatin1(kSendspinService);
                    }
                }
                rec.targetHost = target;
                rec.port = port;
                if (m_hostToIpv4.contains(target.toLower())) {
                    rec.ipv4 = m_hostToIpv4.value(target.toLower());
                } else if (m_socket && m_scanning) {
                    const QByteArray aQuery = buildHostQuery(target, kDnsTypeA, m_unicastFallback);
                    sendDatagramToAllInterfaces(aQuery);
                }
                changed = true;
            }
        } else if (rtype == kDnsTypeTxt) {
            if (!isRelevantInstanceName(rrLower)
                || (!m_servicesByInstance.contains(rrLower)
                    && m_servicesByInstance.size() >= kMaxCachedRecords)) {
                offset = rdataEnd;
                continue;
            }
            ServiceRecord &rec = m_servicesByInstance[rrLower];
            if (rec.instanceName.isEmpty()) {
                rec.instanceName = rrName;
            }
            int txtPos = offset;
            while (txtPos < rdataEnd) {
                const quint8 kvLen = static_cast<quint8>(packet.at(txtPos));
                ++txtPos;
                if (txtPos + kvLen > rdataEnd) {
                    break;
                }
                const QString entry = QString::fromUtf8(packet.constData() + txtPos, kvLen);
                txtPos += kvLen;
                const int eqIdx = entry.indexOf(QLatin1Char('='));
                if (eqIdx <= 0) {
                    continue;
                }
                const QString k = entry.left(eqIdx).toLower();
                const QString v = entry.mid(eqIdx + 1);
                if (k == QLatin1String("server_name") || k == QLatin1String("name")) {
                    if (!v.isEmpty()) {
                        rec.displayName = v;
                    }
                } else if (k == QLatin1String("base_url")) {
                    rec.baseUrl = v;
                } else if (k == QLatin1String("server_id")) {
                    rec.serverId = v;
                } else if (k == QLatin1String("version") || k == QLatin1String("server_version")) {
                    rec.version = v;
                }
            }
            changed = true;
        } else if (rtype == kDnsTypeA && rdLength == 4) {
            const quint32 ipv4 = readU32(packet, offset);
            const QString ipStr = QHostAddress(ipv4).toString();
            bool referencedByService = false;
            for (auto it = m_servicesByInstance.begin(); it != m_servicesByInstance.end(); ++it) {
                if (it->targetHost.toLower() == rrLower) {
                    it->ipv4 = ipStr;
                    referencedByService = true;
                    changed = true;
                }
            }
            if (!m_hostToIpv4.contains(rrLower) && m_hostToIpv4.size() >= kMaxCachedRecords) {
                QSet<QString> referencedHosts;
                for (auto it = m_servicesByInstance.cbegin(); it != m_servicesByInstance.cend(); ++it) {
                    if (!it->targetHost.isEmpty()) {
                        referencedHosts.insert(it->targetHost.toLower());
                    }
                }
                for (auto hostIt = m_hostToIpv4.begin(); hostIt != m_hostToIpv4.end(); ++hostIt) {
                    if (!referencedHosts.contains(hostIt.key())) {
                        m_hostToIpv4.erase(hostIt);
                        break;
                    }
                }
            }
            if (m_hostToIpv4.contains(rrLower) || referencedByService || m_hostToIpv4.size() < kMaxCachedRecords) {
                m_hostToIpv4.insert(rrLower, ipStr);
            }
        }

        offset = rdataEnd;
    }

    if (changed) {
        rebuildServerList();
    }
}

void MdnsDiscovery::rebuildServerList()
{
    struct Candidate {
        const ServiceRecord *rec = nullptr;
        bool isMass = false;
        QString hostOrIp;
        QString url;
        QString normUrl;
        QString urlHost;
        QString displayName;
    };

    std::vector<Candidate> candidates;
    candidates.reserve(static_cast<size_t>(m_servicesByInstance.size()));

    for (auto it = m_servicesByInstance.cbegin(); it != m_servicesByInstance.cend(); ++it) {
        const ServiceRecord &rec = it.value();
        const bool isMass = (rec.serviceType == QLatin1String(kMassService));
        if (!isMass && rec.serviceType != QLatin1String(kSendspinService)) {
            continue;
        }
        if (rec.port == 0 && rec.baseUrl.isEmpty()) {
            continue;
        }
        const QString hostOrIp = !rec.ipv4.isEmpty() ? rec.ipv4 : rec.targetHost;
        QString url = rec.baseUrl.trimmed();
        if (!url.isEmpty() && !isValidLanBaseUrl(url, rec)) {
            url.clear();
        }
        if (url.isEmpty() && !hostOrIp.isEmpty() && rec.port > 0) {
            // _mass._tcp defaults to HTTP port (typically 8095).
            const quint16 maPort = isMass ? rec.port : quint16(8095);
            url = QStringLiteral("http://%1:%2").arg(hostOrIp).arg(maPort);
        }
        if (url.isEmpty()) {
            continue;
        }

        const QUrl parsed = QUrl::fromUserInput(url);
        const QString normUrl = parsed.isValid()
                                    ? parsed.adjusted(QUrl::StripTrailingSlash).toString().toLower()
                                    : url.toLower();
        const QString name = rec.displayName.isEmpty() ? rec.instanceName : rec.displayName;
        candidates.push_back(Candidate{
            &rec,
            isMass,
            hostOrIp,
            url,
            normUrl,
            parsed.host().toLower(),
            name
        });
    }

    // Prefer _mass._tcp.local (authoritative MA advertisement) over _sendspin-server._tcp.local,
    // and resolved IPv4 / explicit base_url records over unresolved ones.
    std::sort(candidates.begin(), candidates.end(), [](const Candidate &a, const Candidate &b) {
        if (a.isMass != b.isMass) {
            return a.isMass;
        }
        const bool aHasIp = !a.rec->ipv4.isEmpty();
        const bool bHasIp = !b.rec->ipv4.isEmpty();
        if (aHasIp != bHasIp) {
            return aHasIp;
        }
        const bool aHasBase = !a.rec->baseUrl.isEmpty();
        const bool bHasBase = !b.rec->baseUrl.isEmpty();
        if (aHasBase != bHasBase) {
            return aHasBase;
        }
        const int nameCmp = QString::compare(a.displayName, b.displayName, Qt::CaseInsensitive);
        if (nameCmp != 0) {
            return nameCmp < 0;
        }
        return a.normUrl < b.normUrl;
    });

    // Deduplicate servers that advertise both _mass._tcp and _sendspin-server._tcp
    // (or multiple NICs) by URL, server_id, and host so the list isn't full of twins.
    QSet<QString> seenUrls;
    QSet<QString> seenServerIds;
    QSet<QString> seenMassHosts;
    QVariantList list;

    for (const Candidate &cand : candidates) {
        const ServiceRecord &rec = *cand.rec;
        if (seenUrls.contains(cand.normUrl)) {
            continue;
        }
        if (!rec.serverId.isEmpty() && seenServerIds.contains(rec.serverId)) {
            continue;
        }
        if (!cand.isMass) {
            const QString ipv4Lower = rec.ipv4.toLower();
            const QString targetLower = rec.targetHost.toLower();
            if ((!ipv4Lower.isEmpty() && seenMassHosts.contains(ipv4Lower))
                || (!targetLower.isEmpty() && seenMassHosts.contains(targetLower))
                || (!cand.urlHost.isEmpty() && seenMassHosts.contains(cand.urlHost))) {
                continue;
            }
        }

        seenUrls.insert(cand.normUrl);
        if (!rec.serverId.isEmpty()) {
            seenServerIds.insert(rec.serverId);
        }
        if (cand.isMass) {
            if (!rec.ipv4.isEmpty()) {
                seenMassHosts.insert(rec.ipv4.toLower());
            }
            if (!rec.targetHost.isEmpty()) {
                seenMassHosts.insert(rec.targetHost.toLower());
            }
            if (!cand.urlHost.isEmpty()) {
                seenMassHosts.insert(cand.urlHost);
            }
        }

        QVariantMap item;
        item.insert(QStringLiteral("name"), cand.displayName);
        item.insert(QStringLiteral("url"), cand.url);
        item.insert(QStringLiteral("host"), cand.hostOrIp);
        item.insert(QStringLiteral("port"), static_cast<int>(rec.port));
        item.insert(QStringLiteral("serviceType"), rec.serviceType);
        item.insert(QStringLiteral("serverId"), rec.serverId);
        item.insert(QStringLiteral("version"), rec.version);
        list.append(item);
    }

    std::sort(list.begin(), list.end(), [](const QVariant &va, const QVariant &vb) {
        const QVariantMap a = va.toMap();
        const QVariantMap b = vb.toMap();
        const QString nameA = a.value(QStringLiteral("name")).toString();
        const QString nameB = b.value(QStringLiteral("name")).toString();
        const int foldedCmp = QString::localeAwareCompare(nameA.toCaseFolded(), nameB.toCaseFolded());
        if (foldedCmp != 0) {
            return foldedCmp < 0;
        }
        const int exactCmp = QString::localeAwareCompare(nameA, nameB);
        if (exactCmp != 0) {
            return exactCmp < 0;
        }
        return a.value(QStringLiteral("url")).toString() < b.value(QStringLiteral("url")).toString();
    });

    m_servers = list;
    emit serversChanged();
}

} // namespace ma
