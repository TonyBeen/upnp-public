/*************************************************************************
    > File Name: upnpc.cc
    > Author: eular
    > Brief:
    > Created Time: Mon 26 Jan 2026 04:49:06 PM CST
 ************************************************************************/

#include <cstring>
#include <cstdio>
#include <cerrno>
#include <cstdlib>
#include <string>
#include <vector>
#include <algorithm>
#include <iostream>
#include <map>
#include <memory>
#include <utility>

#if defined(_WIN32) || defined(_WIN64)
#include <winsock2.h>
#include <iphlpapi.h>
#include <ws2tcpip.h>
#pragma comment(lib, "iphlpapi.lib")
#pragma comment(lib, "ws2_32.lib")
#else
#include <sys/types.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#endif

#include <event/loop.h>
#include <event/timer.h>

#include <utils/CLI11.hpp>

#include <upnp/gateway_discovery.h>
#include <upnp/mapper.h>
#include <upnp/unmapper.h>
#include <tinyxml2.h>
#include <ctime>
#include "http_client.h"
#include "socket_utils.h"

#if defined(UPNP_ENABLE_LOG)
#include <log2/log.h>
#endif

#define DEFAULT_DESCRIPTION     "UPnP Mapper"
#define DEFAULT_DURATION        604800
static uint32_t g_checkTimeout = 60000; // 1 minutes


struct PortProto {
    int32_t     exPort;     // external port
    int32_t     inPort;     // internal port
    std::string description;// description
    std::string proto;      // protocol, TCP or UDP, uppercase
};

static bool ParsePortNumber(const std::string &text, int32_t &port)
{
    if (text.empty() || text[0] == '-') {
        return false;
    }

    errno = 0;
    char *end = nullptr;
    long value = std::strtol(text.c_str(), &end, 10);
    if (errno != 0 || end == text.c_str() || *end != '\0' || value <= 0 || value > 65535) {
        return false;
    }

    port = static_cast<int32_t>(value);
    return true;
}

/**
 * @brief CLI11解析自定义参数
 *
 * 格式: exPort:inPort/Proto/Description
 * 示例: 8080:80/TCP/WebServer 或 1234:1234:UDP:GameServer
 *
 * @param in 
 * @param pp 
 * @return std::istream& 
 */
std::istream& operator>>(std::istream& in, PortProto& pp) {
    std::string token;
    std::getline(in, token);
    if (token.empty()) {
        in.setstate(std::ios::failbit);
        return in;
    }

    // 1. 找第一个分隔符 (外部端口 和 内部端口 之间)
    size_t sep1 = token.find(':');
    if (sep1 == std::string::npos) {
        in.setstate(std::ios::failbit);
        return in;
    }

    // 2. 找第二个分隔符 (内部端口 和 协议 之间) - 支持 '/' 或 ':'
    size_t sep2 = token.find('/', sep1 + 1);
    if (sep2 == std::string::npos) {
        sep2 = token.find(':', sep1 + 1);
    }
    if (sep2 == std::string::npos) {
        in.setstate(std::ios::failbit);
        return in;
    }

    // 3. 找第三个分隔符 (协议 和 描述 之间) - 可选
    // 如果没有第三个分隔符，说明用户没填描述，默认为空
    size_t sep3 = token.find('/', sep2 + 1);
    if (sep3 == std::string::npos) {
        sep3 = token.find(':', sep2 + 1);
    }

    // 解析端口
    if (!ParsePortNumber(token.substr(0, sep1), pp.exPort) ||
        !ParsePortNumber(token.substr(sep1 + 1, sep2 - sep1 - 1), pp.inPort)) {
        in.setstate(std::ios::failbit);
        return in;
    }

    // 解析协议
    if (sep3 == std::string::npos) {
        // 没有描述的情况: 8080:80/TCP
        pp.proto = token.substr(sep2 + 1);
        pp.description = DEFAULT_DESCRIPTION;
    } else {
        // 有描述的情况: 8080:80/TCP/MyWeb
        pp.proto = token.substr(sep2 + 1, sep3 - sep2 - 1);
        pp.description = token.substr(sep3 + 1);
    }

    // 协议转大写并校验
    std::transform(pp.proto.begin(), pp.proto.end(), pp.proto.begin(), ::toupper);
    if (pp.proto != "TCP" && pp.proto != "UDP") {
        in.setstate(std::ios::failbit);
    }

    return in;
}
using IfaceIP = std::pair<std::string, std::string>;

static std::vector<IfaceIP> ListAvailableInterfaceIPs()
{
    std::vector<IfaceIP> results;

#if defined(_WIN32) || defined(_WIN64)
    WSADATA wsaData;
    if (WSAStartup(MAKEWORD(2, 2), &wsaData) != 0) {
        return results;
    }
    ULONG bufferSize = 15000;
    std::vector<char> buffer(bufferSize);
    IP_ADAPTER_ADDRESSES *adapters = reinterpret_cast<IP_ADAPTER_ADDRESSES *>(buffer.data());
    DWORD result = GetAdaptersAddresses(AF_INET, GAA_FLAG_INCLUDE_PREFIX, nullptr, adapters, &bufferSize);
    if (result == ERROR_BUFFER_OVERFLOW) {
        buffer.resize(bufferSize);
        adapters = reinterpret_cast<IP_ADAPTER_ADDRESSES *>(buffer.data());
        result = GetAdaptersAddresses(AF_INET, GAA_FLAG_INCLUDE_PREFIX, nullptr, adapters, &bufferSize);
    }
    if (result == NO_ERROR) {
        for (IP_ADAPTER_ADDRESSES *adapter = adapters; adapter != nullptr; adapter = adapter->Next) {
            if (adapter->OperStatus != IfOperStatusUp || adapter->IfType == IF_TYPE_SOFTWARE_LOOPBACK) {
                continue;
            }
            for (IP_ADAPTER_UNICAST_ADDRESS *address = adapter->FirstUnicastAddress;
                 address != nullptr; address = address->Next) {
                if (address->Address.lpSockaddr->sa_family != AF_INET) {
                    continue;
                }
                char text[INET_ADDRSTRLEN] = {};
                const sockaddr_in *ipv4 = reinterpret_cast<const sockaddr_in *>(address->Address.lpSockaddr);
                if (inet_ntop(AF_INET, &ipv4->sin_addr, text, sizeof(text)) != nullptr) {
                    results.emplace_back(adapter->AdapterName, text);
                }
            }
        }
    }
    WSACleanup();
#else
    ifaddrs *interfaces = nullptr;
    if (getifaddrs(&interfaces) != 0) {
        return results;
    }
    for (ifaddrs *item = interfaces; item != nullptr; item = item->ifa_next) {
        if (item->ifa_addr == nullptr || item->ifa_addr->sa_family != AF_INET ||
            (item->ifa_flags & (IFF_UP | IFF_RUNNING)) != (IFF_UP | IFF_RUNNING) ||
            (item->ifa_flags & IFF_LOOPBACK) != 0) {
            continue;
        }
        char text[INET_ADDRSTRLEN] = {};
        const sockaddr_in *ipv4 = reinterpret_cast<const sockaddr_in *>(item->ifa_addr);
        if (inet_ntop(AF_INET, &ipv4->sin_addr, text, sizeof(text)) != nullptr) {
            results.emplace_back(item->ifa_name, text);
        }
    }
    freeifaddrs(interfaces);
#endif

    std::sort(results.begin(), results.end());
    results.erase(std::unique(results.begin(), results.end()), results.end());
    return results;
}

static std::vector<IfaceIP> SelectInterfaceIPs(const std::string &selector)
{
    std::vector<IfaceIP> results;
    std::vector<eular::upnp::NetInterface> ifaces;
    if (eular::upnp::GetActiveIPv4Interfaces(ifaces, selector.empty())) {
        for (const auto &item : ifaces) {
            results.emplace_back(item.name, item.ip);
        }
    }
    if (selector.empty()) {
        return results;
    }
    results.erase(std::remove_if(results.begin(), results.end(), [&selector] (const IfaceIP &item) {
        return item.first != selector && item.second != selector;
    }), results.end());
    return results;
}

class UpnpcController {
public:
    UpnpcController(ev::EventLoop *loop, std::vector<eular::upnp::MappedInfo> tasks,
                    std::string interface, uint32_t checkTimeout, std::string url = "") :
        m_loop(loop),
        m_tasks(std::move(tasks)),
        m_interface(std::move(interface)),
        m_checkTimeout(checkTimeout),
        m_url(std::move(url))
    {
        m_timer.reset(loop->loop(), [this] { beginCycle(); });
    }

    void start()
    {
        schedule(0);
    }

private:
    struct TrackedMapping {
        eular::upnp::MappingStatus status;
        std::string description;
    };

    struct GatewayState {
        eular::upnp::GatewayInfo gateway;
        std::string activeIp;
        std::vector<TrackedMapping> mappings;
    };

    static bool HasPath(const eular::upnp::GatewayInfo &gateway, const std::string &localIp)
    {
        for (const auto &path : gateway.paths) {
            if (path.localIp == localIp) {
                return true;
            }
        }
        return false;
    }

    static eular::upnp::GatewayPath FindPath(const eular::upnp::GatewayInfo &gateway,
                                              const std::string &localIp)
    {
        for (const auto &path : gateway.paths) {
            if (path.localIp == localIp) {
                return path;
            }
        }
        return {};
    }

    static eular::upnp::GatewayInfo PreferPath(eular::upnp::GatewayInfo gateway,
                                                const std::string &localIp)
    {
        auto it = std::find_if(gateway.paths.begin(), gateway.paths.end(), [&localIp] (const eular::upnp::GatewayPath &path) {
            return path.localIp == localIp;
        });
        if (it != gateway.paths.end()) {
            std::rotate(gateway.paths.begin(), it, gateway.paths.end());
        }
        return gateway;
    }

    static std::string GatewayKey(const eular::upnp::GatewayInfo &gateway)
    {
        if (!gateway.udn.empty()) {
            return "udn:" + gateway.udn;
        }

        const eular::upnp::GatewayPath &path = gateway.paths.front();
        return "path:" + path.interfaceName + ":" + path.localIp + ":" + gateway.location;
    }

    void schedule(uint32_t delay)
    {
        m_timer.start(delay);
    }

    void beginCycle()
    {
        m_cycleOk = true;
        m_discovery = std::make_unique<eular::upnp::GatewayDiscovery>(m_loop);
        auto onDiscoveryDone = [this] (int32_t code) {
            if (code != eular::upnp::UpnpCode::OK || m_discovery->gateways().empty()) {
                printf("Gateway discovery failed, code: %d\n", code);
                m_cycleOk = false;
                finishCycle();
                return;
            }
            m_pending = m_discovery->gateways();
            m_pendingIndex = 0;
            reconcileNext();
        };

        if (!m_url.empty()) {
            printf("Discovering gateway by URL: %s\n", m_url.c_str());
            m_discovery->discoverByUrl(m_url, m_interface, std::move(onDiscoveryDone));
            return;
        }

        const std::vector<IfaceIP> interfaces = SelectInterfaceIPs(m_interface);
        if (interfaces.empty()) {
            printf("No eligible IPv4 interfaces%s. Retrying in 5000 ms.\n",
                   m_interface.empty() ? "" : " matching --interface");
            schedule(5000);
            return;
        }

        std::vector<std::string> localIps;
        for (const auto &item : interfaces) {
            printf("Interface: %s, IP: %s\n", item.first.c_str(), item.second.c_str());
            localIps.push_back(item.second);
        }

        m_discovery->discover(localIps, std::move(onDiscoveryDone));
    }

    void reconcileNext()
    {
        if (m_pendingIndex >= m_pending.size()) {
            finishCycle();
            return;
        }

        const eular::upnp::GatewayInfo &gateway = m_pending[m_pendingIndex];
        const std::string gatewayKey = GatewayKey(gateway);
        auto state = m_states.find(gatewayKey);
        if (state == m_states.end()) {
            printf("Mapping new gateway: %s\n", gateway.location.c_str());
            mapGateway(gateway);
            return;
        }

        if (!HasPath(gateway, state->second.activeIp)) {
            printf("Gateway %s lost path %s; migrating to %s\n", gateway.location.c_str(),
                   state->second.activeIp.c_str(), gateway.paths.front().localIp.c_str());
            deleteAndRemap(state->second, gateway);
            return;
        }

        verifyMappings(state->second, PreferPath(gateway, state->second.activeIp));
    }

    void verifyMappings(GatewayState &state, const eular::upnp::GatewayInfo &gateway)
    {
        if (state.mappings.empty()) {
            mapGateway(gateway);
            return;
        }

        const eular::upnp::GatewayPath path = FindPath(gateway, state.activeIp);
        const eular::upnp::MappingStatus &mapped = state.mappings.front().status;
        m_unmapper = std::make_unique<eular::upnp::UnMapper>(m_loop,
            [this, gatewayKey = GatewayKey(gateway), gateway] (eular::upnp::UnMapper *unmapper, int32_t code) {
                bool valid = code == eular::upnp::UpnpCode::OK;
                const GatewayState &state = m_states.at(gatewayKey);
                if (valid) {
                    const auto &entries = unmapper->getMappedPorts();
                    for (const auto &mapping : state.mappings) {
                        bool found = false;
                        for (const auto &entry : entries) {
                            if (entry.second.proto == mapping.status.proto &&
                                entry.second.externalPort == mapping.status.externalPort &&
                                entry.second.internalPort == mapping.status.internalPort &&
                                entry.second.internalIp == mapping.status.internalIp &&
                                entry.second.description == mapping.description) {
                                found = true;
                                break;
                            }
                        }
                        if (!found) {
                            valid = false;
                            break;
                        }
                    }
                }
                m_unmapper.reset();
                if (valid) {
                    m_states.at(gatewayKey).gateway = gateway;
                    ++m_pendingIndex;
                    reconcileNext();
                } else {
                    printf("Gateway %s needs mapping repair\n", gateway.location.c_str());
                    mapGateway(gateway);
                }
            });
        m_unmapper->setControlUrl(mapped.controlUrl);
        m_unmapper->setServiceType(mapped.serviceType);
        m_unmapper->setLocalAddress(path.localIp);
        m_unmapper->setNicName(path.interfaceName);
        m_unmapper->cleanMappedPorts(std::vector<eular::upnp::UnMapInfo>{});
    }

    void deleteAndRemap(const GatewayState &state, const eular::upnp::GatewayInfo &gateway)
    {
        const eular::upnp::GatewayPath path = gateway.paths.front();
        const eular::upnp::MappingStatus &mapped = state.mappings.front().status;
        std::vector<eular::upnp::UnMapInfo> tasks;
        for (const auto &mapping : state.mappings) {
            tasks.push_back({mapping.status.proto, mapping.status.externalPort, mapping.description, eular::upnp::UpnpCode::OK});
        }

        m_unmapper = std::make_unique<eular::upnp::UnMapper>(m_loop,
            [this, gateway] (eular::upnp::UnMapper *, int32_t code) {
                if (code != eular::upnp::UpnpCode::OK) {
                    printf("Previous mapping cleanup failed, code: %d; remapping anyway\n", code);
                }
                // The mapper can replace a stale rule when the cleanup was incomplete.
                m_unmapper.reset();
                mapGateway(gateway);
            });
        m_unmapper->setControlUrl(mapped.controlUrl);
        m_unmapper->setServiceType(mapped.serviceType);
        m_unmapper->setLocalAddress(path.localIp);
        m_unmapper->setNicName(path.interfaceName);
        m_unmapper->cleanMappedPorts(tasks);
    }

    void mapGateway(const eular::upnp::GatewayInfo &gateway)
    {
        m_mapper = std::make_unique<eular::upnp::Mapper>(m_loop, gateway);
        m_mapper->mapPorts(m_tasks, [this, gateway] (int32_t code) {
            std::vector<eular::upnp::MappingStatus> statuses = m_mapper->getMappedPorts();
            m_mapper.reset();
            if (code != eular::upnp::UpnpCode::OK || statuses.size() != m_tasks.size()) {
                printf("Gateway mapping failed for %s, code: %d\n", gateway.location.c_str(), code);
                m_cycleOk = false;
                ++m_pendingIndex;
                reconcileNext();
                return;
            }

            GatewayState &state = m_states[GatewayKey(gateway)];
            state.gateway = gateway;
            state.activeIp = statuses.front().internalIp;
            state.mappings.clear();
            for (size_t index = 0; index < statuses.size(); ++index) {
                const auto &status = statuses[index];
                printf("Gateway %s: %s %u->%s:%u, external IP %s, status %d\n",
                       gateway.location.c_str(), status.proto == eular::upnp::Protocol::TCP ? "TCP" : "UDP",
                       status.externalPort, status.internalIp.c_str(), status.internalPort,
                       status.externalIp.c_str(), status.status);
                if (status.status != eular::upnp::UpnpCode::OK) {
                    m_cycleOk = false;
                    continue;
                }
                state.mappings.push_back({status, m_tasks[index].description});
            }
            if (state.mappings.size() != m_tasks.size()) {
                m_cycleOk = false;
            }
            ++m_pendingIndex;
            reconcileNext();
        });
    }

    void finishCycle()
    {
        m_discovery.reset();
        schedule(m_cycleOk ? m_checkTimeout : 5000);
    }

    ev::EventLoop *m_loop{};
    ev::EventTimer m_timer;
    std::vector<eular::upnp::MappedInfo> m_tasks;
    std::string m_interface;
    uint32_t m_checkTimeout{};
    std::string m_url;
    bool m_cycleOk{true};
    size_t m_pendingIndex{0};
    std::vector<eular::upnp::GatewayInfo> m_pending;
    std::map<std::string, GatewayState> m_states;
    std::unique_ptr<eular::upnp::GatewayDiscovery> m_discovery;
    std::unique_ptr<eular::upnp::Mapper> m_mapper;
    std::unique_ptr<eular::upnp::UnMapper> m_unmapper;
};

static bool ParseDeleteArgs(const std::vector<std::string> &args, uint16_t &port, eular::upnp::Protocol &proto)
{
    if (args.empty()) {
        return false;
    }
    std::string portStr;
    std::string protoStr;
    if (args.size() == 1) {
        const std::string &s = args[0];
        size_t sep = s.find_first_of(" /:");
        if (sep == std::string::npos) {
            return false;
        }
        portStr = s.substr(0, sep);
        protoStr = s.substr(sep + 1);
        while (!protoStr.empty() && (protoStr[0] == ' ' || protoStr[0] == '/' || protoStr[0] == ':')) {
            protoStr.erase(0, 1);
        }
    } else {
        portStr = args[0];
        protoStr = args[1];
    }

    int32_t p = 0;
    if (!ParsePortNumber(portStr, p)) {
        return false;
    }
    port = static_cast<uint16_t>(p);

    std::transform(protoStr.begin(), protoStr.end(), protoStr.begin(), ::toupper);
    if (protoStr == "TCP") {
        proto = eular::upnp::Protocol::TCP;
    } else if (protoStr == "UDP") {
        proto = eular::upnp::Protocol::UDP;
    } else {
        return false;
    }
    return true;
}

static bool ParseAddArgs(const std::vector<std::string> &args,
                         std::string &ip, uint16_t &inPort, uint16_t &exPort,
                         eular::upnp::Protocol &proto, uint32_t &duration, std::string &desc,
                         uint32_t defaultDuration, const std::string &defaultDesc)
{
    if (args.size() < 4) {
        return false;
    }
    ip = args[0];
    int32_t p1 = 0, p2 = 0;
    if (!ParsePortNumber(args[1], p1) || !ParsePortNumber(args[2], p2)) {
        return false;
    }
    inPort = static_cast<uint16_t>(p1);
    exPort = static_cast<uint16_t>(p2);

    std::string protoStr = args[3];
    std::transform(protoStr.begin(), protoStr.end(), protoStr.begin(), ::toupper);
    if (protoStr == "TCP") {
        proto = eular::upnp::Protocol::TCP;
    } else if (protoStr == "UDP") {
        proto = eular::upnp::Protocol::UDP;
    } else {
        return false;
    }

    duration = defaultDuration;
    if (args.size() >= 5) {
        errno = 0;
        char *end = nullptr;
        unsigned long val = std::strtoul(args[4].c_str(), &end, 10);
        if (errno == 0 && end != args[4].c_str() && *end == '\0') {
            duration = static_cast<uint32_t>(val);
        }
    }

    desc = defaultDesc;
    if (args.size() >= 6) {
        desc = args[5];
    }
    return true;
}

static bool ParseRedirectArgs(const std::vector<std::string> &args,
                              uint16_t &inPort, uint16_t &exPort,
                              eular::upnp::Protocol &proto, uint32_t &duration, std::string &desc,
                              uint32_t defaultDuration, const std::string &defaultDesc)
{
    if (args.size() < 2) {
        return false;
    }
    int32_t p1 = 0;
    if (!ParsePortNumber(args[0], p1)) {
        return false;
    }
    inPort = static_cast<uint16_t>(p1);
    exPort = inPort;

    size_t protoIdx = 1;
    int32_t p2 = 0;
    if (ParsePortNumber(args[1], p2)) {
        exPort = static_cast<uint16_t>(p2);
        protoIdx = 2;
    }

    if (protoIdx >= args.size()) {
        return false;
    }

    std::string protoStr = args[protoIdx];
    std::transform(protoStr.begin(), protoStr.end(), protoStr.begin(), ::toupper);
    if (protoStr == "TCP") {
        proto = eular::upnp::Protocol::TCP;
    } else if (protoStr == "UDP") {
        proto = eular::upnp::Protocol::UDP;
    } else {
        return false;
    }

    duration = defaultDuration;
    size_t durIdx = protoIdx + 1;
    if (durIdx < args.size()) {
        errno = 0;
        char *end = nullptr;
        unsigned long val = std::strtoul(args[durIdx].c_str(), &end, 10);
        if (errno == 0 && end != args[durIdx].c_str() && *end == '\0') {
            duration = static_cast<uint32_t>(val);
            ++durIdx;
        }
    }

    desc = defaultDesc;
    if (durIdx < args.size()) {
        desc = args[durIdx];
    }
    return true;
}

static int CaseInsensitiveCompare(const char *left, const char *right)
{
#if defined(_WIN32)
    return _stricmp(left, right);
#else
    return strcasecmp(left, right);
#endif
}

static tinyxml2::XMLElement *FindElement(tinyxml2::XMLElement *root, const std::string &name)
{
    if (!root) {
        return nullptr;
    }

    if (root->Value() && CaseInsensitiveCompare(root->Value(), name.c_str()) == 0) {
        return root;
    }

    for (tinyxml2::XMLElement *child = root->FirstChildElement(); child; child = child->NextSiblingElement()) {
        tinyxml2::XMLElement *ret = FindElement(child, name);
        if (ret != nullptr) {
            return ret;
        }
    }

    return nullptr;
}

struct IgdStatusInfo {
    bool hasConnectionType{false};
    std::string connectionType;

    bool hasStatusInfo{false};
    std::string status;
    uint32_t uptime{0};
    std::string lastConnectionError;

    bool hasLinkProperties{false};
    uint64_t bitRateDown{0};
    uint64_t bitRateUp{0};

    bool hasExternalIp{false};
    std::string externalIp;
};

static void DisplayInfos(const IgdStatusInfo &info)
{
    if (info.hasConnectionType && !info.connectionType.empty()) {
        printf("Connection Type : %s\n", info.connectionType.c_str());
    } else {
        printf("GetConnectionTypeInfo failed.\n");
    }

    if (info.hasStatusInfo) {
        printf("Status : %s, uptime=%us, LastConnectionError : %s\n",
               info.status.c_str(), info.uptime, info.lastConnectionError.c_str());
        time_t time_started = time(nullptr) - static_cast<time_t>(info.uptime);
        char time_buf[64] = {0};
#if defined(_WIN32) || defined(_WIN64)
        ctime_s(time_buf, sizeof(time_buf), &time_started);
#else
        ctime_r(&time_started, time_buf);
#endif
        if (time_buf[0] != '\0') {
            printf("  Time started : %s", time_buf);
        }
    } else {
        printf("GetStatusInfo failed.\n");
    }

    if (info.hasLinkProperties) {
        printf("MaxBitRateDown : %llu bps", static_cast<unsigned long long>(info.bitRateDown));
        if (info.bitRateDown >= 1000000) {
            printf(" (%llu.%llu Mbps)",
                   static_cast<unsigned long long>(info.bitRateDown / 1000000),
                   static_cast<unsigned long long>((info.bitRateDown % 1000000) / 100000));
        } else if (info.bitRateDown >= 1000) {
            printf(" (%llu KBps)", static_cast<unsigned long long>(info.bitRateDown / 1000));
        }
        printf("   MaxBitRateUp %llu bps", static_cast<unsigned long long>(info.bitRateUp));
        if (info.bitRateUp >= 1000000) {
            printf(" (%llu.%llu Mbps)",
                   static_cast<unsigned long long>(info.bitRateUp / 1000000),
                   static_cast<unsigned long long>((info.bitRateUp % 1000000) / 100000));
        } else if (info.bitRateUp >= 1000) {
            printf(" (%llu KBps)", static_cast<unsigned long long>(info.bitRateUp / 1000));
        }
        printf("\n");
    } else {
        printf("GetLinkProperties failed.\n");
    }

    if (info.hasExternalIp && !info.externalIp.empty()) {
        printf("ExternalIPAddress = %s\n", info.externalIp.c_str());
    } else {
        printf("GetExternalIPAddress failed.\n");
    }
}

class GatewayStatusFetcher {
public:
    using Callback = std::function<void(const IgdStatusInfo &)>;

    GatewayStatusFetcher(ev::EventLoop *loop,
                         const eular::upnp::GatewayInfo &gateway,
                         Callback cb)
        : m_loop(loop),
          m_gateway(gateway),
          m_cb(std::move(cb)),
          m_alive(std::make_shared<bool>(true))
    {
        m_client = std::make_unique<http::AsyncClient>(loop->loop());
        if (!m_gateway.paths.empty()) {
            m_client->setLocalAddress(m_gateway.paths.front().localIp);
            m_client->setNic(m_gateway.paths.front().interfaceName);
        }
    }

    ~GatewayStatusFetcher()
    {
        if (m_alive) {
            *m_alive = false;
        }
    }

    void start()
    {
        step1_GetConnectionTypeInfo();
    }

private:
    static std::string BuildSoapBody(const std::string &action, const std::string &serviceType, const std::string &args = "")
    {
        return "<?xml version=\"1.0\"?>\r\n"
               "<s:Envelope xmlns:s=\"http://schemas.xmlsoap.org/soap/envelope/\" "
               "s:encodingStyle=\"http://schemas.xmlsoap.org/soap/encoding/\">\r\n"
               "<s:Body>\r\n"
               "<u:" + action + " xmlns:u=\"" + serviceType + "\">" + args + "</u:" + action + ">\r\n"
               "</s:Body>\r\n"
               "</s:Envelope>\r\n";
    }

    void step1_GetConnectionTypeInfo()
    {
        if (m_gateway.services.empty()) {
            finish();
            return;
        }

        const auto &service = m_gateway.services.front();
        std::string action = '"' + service.serviceType + "#GetConnectionTypeInfo\"";
        std::string body = BuildSoapBody("GetConnectionTypeInfo", service.serviceType);

        m_client->clearHeaders();
        m_client->appendHeader("Connection", "close");
        m_client->appendHeader("SOAPAction", action);
        m_client->appendHeader("Content-Type", "text/xml; charset=\"utf-8\"");

        std::weak_ptr<bool> alive = m_alive;
        m_client->post(service.controlUrl, body,
            [this, alive](int code, const std::string &resp) {
                auto flag = alive.lock();
                if (!flag || !*flag) return;
                if (code == 200) {
                    tinyxml2::XMLDocument doc;
                    if (doc.Parse(resp.c_str(), resp.size()) == tinyxml2::XML_SUCCESS && doc.RootElement()) {
                        auto node = FindElement(doc.RootElement(), "NewConnectionType");
                        if (node && node->GetText()) {
                            m_info.hasConnectionType = true;
                            m_info.connectionType = node->GetText();
                        }
                    }
                }
                step2_GetStatusInfo();
            },
            [this, alive](const std::string &) {
                auto flag = alive.lock();
                if (!flag || !*flag) return;
                step2_GetStatusInfo();
            });
    }

    void step2_GetStatusInfo()
    {
        if (m_gateway.services.empty()) {
            finish();
            return;
        }

        const auto &service = m_gateway.services.front();
        std::string action = '"' + service.serviceType + "#GetStatusInfo\"";
        std::string body = BuildSoapBody("GetStatusInfo", service.serviceType);

        m_client->clearHeaders();
        m_client->appendHeader("Connection", "close");
        m_client->appendHeader("SOAPAction", action);
        m_client->appendHeader("Content-Type", "text/xml; charset=\"utf-8\"");

        std::weak_ptr<bool> alive = m_alive;
        m_client->post(service.controlUrl, body,
            [this, alive](int code, const std::string &resp) {
                auto flag = alive.lock();
                if (!flag || !*flag) return;
                if (code == 200) {
                    tinyxml2::XMLDocument doc;
                    if (doc.Parse(resp.c_str(), resp.size()) == tinyxml2::XML_SUCCESS && doc.RootElement()) {
                        auto statusNode = FindElement(doc.RootElement(), "NewConnectionStatus");
                        auto uptimeNode = FindElement(doc.RootElement(), "NewUptime");
                        auto errNode = FindElement(doc.RootElement(), "NewLastConnectionError");
                        if (statusNode && statusNode->GetText()) {
                            m_info.hasStatusInfo = true;
                            m_info.status = statusNode->GetText();
                            if (errNode && errNode->GetText()) {
                                m_info.lastConnectionError = errNode->GetText();
                            }
                            if (uptimeNode && uptimeNode->GetText()) {
                                m_info.uptime = static_cast<uint32_t>(std::strtoul(uptimeNode->GetText(), nullptr, 10));
                            }
                        }
                    }
                }
                step3_GetCommonLinkProperties();
            },
            [this, alive](const std::string &) {
                auto flag = alive.lock();
                if (!flag || !*flag) return;
                step3_GetCommonLinkProperties();
            });
    }

    void step3_GetCommonLinkProperties()
    {
        if (m_gateway.cif.controlUrl.empty() || m_gateway.cif.serviceType.empty()) {
            step4_GetExternalIPAddress();
            return;
        }

        std::string action = '"' + m_gateway.cif.serviceType + "#GetCommonLinkProperties\"";
        std::string body = BuildSoapBody("GetCommonLinkProperties", m_gateway.cif.serviceType);

        m_client->clearHeaders();
        m_client->appendHeader("Connection", "close");
        m_client->appendHeader("SOAPAction", action);
        m_client->appendHeader("Content-Type", "text/xml; charset=\"utf-8\"");

        std::weak_ptr<bool> alive = m_alive;
        m_client->post(m_gateway.cif.controlUrl, body,
            [this, alive](int code, const std::string &resp) {
                auto flag = alive.lock();
                if (!flag || !*flag) return;
                if (code == 200) {
                    tinyxml2::XMLDocument doc;
                    if (doc.Parse(resp.c_str(), resp.size()) == tinyxml2::XML_SUCCESS && doc.RootElement()) {
                        auto downNode = FindElement(doc.RootElement(), "NewLayer1DownstreamMaxBitRate");
                        auto upNode = FindElement(doc.RootElement(), "NewLayer1UpstreamMaxBitRate");
                        if (downNode && downNode->GetText() && upNode && upNode->GetText()) {
                            m_info.hasLinkProperties = true;
                            m_info.bitRateDown = std::strtoull(downNode->GetText(), nullptr, 10);
                            m_info.bitRateUp = std::strtoull(upNode->GetText(), nullptr, 10);
                        }
                    }
                }
                step4_GetExternalIPAddress();
            },
            [this, alive](const std::string &) {
                auto flag = alive.lock();
                if (!flag || !*flag) return;
                step4_GetExternalIPAddress();
            });
    }

    void step4_GetExternalIPAddress()
    {
        if (m_gateway.services.empty()) {
            finish();
            return;
        }

        const auto &service = m_gateway.services.front();
        std::string action = '"' + service.serviceType + "#GetExternalIPAddress\"";
        std::string body = BuildSoapBody("GetExternalIPAddress", service.serviceType);

        m_client->clearHeaders();
        m_client->appendHeader("Connection", "close");
        m_client->appendHeader("SOAPAction", action);
        m_client->appendHeader("Content-Type", "text/xml; charset=\"utf-8\"");

        std::weak_ptr<bool> alive = m_alive;
        m_client->post(service.controlUrl, body,
            [this, alive](int code, const std::string &resp) {
                auto flag = alive.lock();
                if (!flag || !*flag) return;
                if (code == 200) {
                    tinyxml2::XMLDocument doc;
                    if (doc.Parse(resp.c_str(), resp.size()) == tinyxml2::XML_SUCCESS && doc.RootElement()) {
                        auto ipNode = FindElement(doc.RootElement(), "NewExternalIPAddress");
                        if (ipNode && ipNode->GetText()) {
                            m_info.hasExternalIp = true;
                            m_info.externalIp = ipNode->GetText();
                        }
                    }
                }
                finish();
            },
            [this, alive](const std::string &) {
                auto flag = alive.lock();
                if (!flag || !*flag) return;
                finish();
            });
    }

    void finish()
    {
        if (m_cb) {
            auto cb = std::move(m_cb);
            m_cb = nullptr;
            cb(m_info);
        }
    }

    ev::EventLoop *m_loop{};
    eular::upnp::GatewayInfo m_gateway;
    Callback m_cb;
    IgdStatusInfo m_info;
    std::unique_ptr<http::AsyncClient> m_client;
    std::shared_ptr<bool> m_alive;
};

class OneShotRunner {
public:
    enum class Action {
        Status,
        List,
        Delete,
        Add,
    };

    OneShotRunner(ev::EventLoop *loop, Action action,
                  std::string interface, std::string url,
                  std::vector<eular::upnp::MappedInfo> addTasks,
                  std::vector<eular::upnp::UnMapInfo> delTasks) :
        m_loop(loop),
        m_action(action),
        m_interface(std::move(interface)),
        m_url(std::move(url)),
        m_addTasks(std::move(addTasks)),
        m_delTasks(std::move(delTasks)),
        m_alive(std::make_shared<bool>(true))
    {
    }

    ~OneShotRunner()
    {
        if (m_alive) {
            *m_alive = false;
        }
    }

    int exitCode() const { return m_exitCode; }

    void start()
    {
        m_discovery = std::make_unique<eular::upnp::GatewayDiscovery>(m_loop);
        std::weak_ptr<bool> alive = m_alive;

        auto onDiscovered = [this, alive](int32_t code) {
            auto flag = alive.lock();
            if (!flag || !*flag) return;

            if (code != eular::upnp::UpnpCode::OK || m_discovery->gateways().empty()) {
                printf("No UPnP IGD devices found (code %d).\n", code);
                finish(-1);
                return;
            }

            const auto &gateways = m_discovery->gateways();
            printf("Found %zu UPnP IGD device(s):\n", gateways.size());
            for (size_t i = 0; i < gateways.size(); ++i) {
                printf(" [%zu] Location: %s\n", i, gateways[i].location.c_str());
                if (!gateways[i].paths.empty()) {
                    printf("     Local IP: %s (interface: %s)\n",
                           gateways[i].paths.front().localIp.c_str(),
                           gateways[i].paths.front().interfaceName.c_str());
                }
            }
            printf("\n");

            executeAction(gateways.front());
        };

        if (!m_url.empty()) {
            printf("Fetching IGD description from URL: %s ...\n", m_url.c_str());
            m_discovery->discoverByUrl(m_url, m_interface, std::move(onDiscovered));
        } else {
            const std::vector<IfaceIP> interfaces = SelectInterfaceIPs(m_interface);
            if (interfaces.empty()) {
                printf("No eligible IPv4 interfaces%s.\n",
                       m_interface.empty() ? "" : " matching --interface");
                finish(-1);
                return;
            }

            std::vector<std::string> localIps;
            for (const auto &item : interfaces) {
                localIps.push_back(item.second);
            }

            printf("Searching for UPnP IGD devices on network (interfaces: %zu) ...\n", localIps.size());
            m_discovery->discover(localIps, std::move(onDiscovered));
        }
    }

private:
    void executeAction(const eular::upnp::GatewayInfo &gateway)
    {
        if (gateway.services.empty() || gateway.paths.empty()) {
            printf("Selected gateway has no valid services or paths.\n");
            finish(-1);
            return;
        }

        switch (m_action) {
        case Action::Status:
            doStatus(gateway);
            break;
        case Action::List:
            doList(gateway);
            break;
        case Action::Delete:
            doDelete(gateway);
            break;
        case Action::Add:
            doAdd(gateway);
            break;
        }
    }

    void doStatus(const eular::upnp::GatewayInfo &gateway)
    {
        std::weak_ptr<bool> alive = m_alive;
        m_statusFetcher = std::make_unique<GatewayStatusFetcher>(m_loop, gateway,
            [this, alive](const IgdStatusInfo &info) {
                auto flag = alive.lock();
                if (!flag || !*flag) return;
                DisplayInfos(info);
                finish(0);
            });
        m_statusFetcher->start();
    }

    void doList(const eular::upnp::GatewayInfo &gateway)
    {
        std::weak_ptr<bool> alive = m_alive;
        m_statusFetcher = std::make_unique<GatewayStatusFetcher>(m_loop, gateway,
            [this, alive, gateway](const IgdStatusInfo &info) {
                auto flag = alive.lock();
                if (!flag || !*flag) return;
                DisplayInfos(info);
                doListMappings(gateway);
            });
        m_statusFetcher->start();
    }

    void doListMappings(const eular::upnp::GatewayInfo &gateway)
    {
        const auto &path = gateway.paths.front();
        const auto &service = gateway.services.front();
        std::weak_ptr<bool> alive = m_alive;

        m_unmapper = std::make_unique<eular::upnp::UnMapper>(m_loop,
            [this, alive](eular::upnp::UnMapper *unm, int32_t code) {
                auto flag = alive.lock();
                if (!flag || !*flag) return;

                if (code != eular::upnp::UpnpCode::OK) {
                    printf("Failed to list port mappings from router (code: %d)\n", code);
                    finish(-1);
                    return;
                }

                const auto &entries = unm->getMappedPorts();
                printf("Listing UPnP Port Redirections (%zu found):\n", entries.size());
                printf("  %-4s %-6s %-10s %-22s %-12s %s\n",
                       "idx", "proto", "ext_port", "internal_client", "lease(sec)", "description");
                printf("  ----------------------------------------------------------------------\n");
                size_t count = 0;
                for (const auto &pair : entries) {
                    const auto &entry = pair.second;
                    std::string internalAddr = entry.internalIp + ":" + std::to_string(entry.internalPort);
                    printf("  %-4zu %-6s %-10u %-22s %-12u %s\n",
                           count++,
                           entry.proto == eular::upnp::Protocol::TCP ? "TCP" : "UDP",
                           entry.externalPort,
                           internalAddr.c_str(),
                           static_cast<uint32_t>(entry.duration),
                           entry.description.c_str());
                }
                finish(0);
            });

        m_unmapper->setControlUrl(service.controlUrl);
        m_unmapper->setServiceType(service.serviceType);
        m_unmapper->setLocalAddress(path.localIp);
        m_unmapper->setNicName(path.interfaceName);
        m_unmapper->cleanMappedPorts(std::vector<eular::upnp::UnMapInfo>{});
    }

    void doDelete(const eular::upnp::GatewayInfo &gateway)
    {
        const auto &path = gateway.paths.front();
        const auto &service = gateway.services.front();
        std::weak_ptr<bool> alive = m_alive;

        m_unmapper = std::make_unique<eular::upnp::UnMapper>(m_loop,
            [this, alive](eular::upnp::UnMapper *unm, int32_t code) {
                auto flag = alive.lock();
                if (!flag || !*flag) return;

                const auto &tasks = unm->getTasksStatus();
                bool allOk = (code == eular::upnp::UpnpCode::OK);
                for (const auto &task : tasks) {
                    const char *protoStr = (task.proto == eular::upnp::Protocol::TCP ? "TCP" : "UDP");
                    if (task.status == eular::upnp::UpnpCode::OK) {
                        printf("UPNP_DeletePortMapping() returned : 0 (OK)\n");
                        printf("  Deleted redirection: %u %s\n", task.externalPort, protoStr);
                    } else if (task.status == eular::upnp::UpnpCode::NotFound) {
                        printf("UPNP_DeletePortMapping() returned : 714 (NoSuchEntryInArray / Not found)\n");
                        allOk = false;
                    } else {
                        printf("UPNP_DeletePortMapping() failed, status code: %d\n", task.status);
                        allOk = false;
                    }
                }
                finish(allOk ? 0 : -1);
            });

        m_unmapper->setControlUrl(service.controlUrl);
        m_unmapper->setServiceType(service.serviceType);
        m_unmapper->setLocalAddress(path.localIp);
        m_unmapper->setNicName(path.interfaceName);
        m_unmapper->deletePorts(m_delTasks);
    }

    void doAdd(const eular::upnp::GatewayInfo &gateway)
    {
        for (auto &task : m_addTasks) {
            if (task.internalIp.empty()) {
                task.internalIp = gateway.paths.front().localIp;
            }
        }

        m_mapper = std::make_unique<eular::upnp::Mapper>(m_loop, gateway);
        std::weak_ptr<bool> alive = m_alive;

        m_mapper->mapPorts(m_addTasks, [this, alive](int32_t code) {
            auto flag = alive.lock();
            if (!flag || !*flag) return;

            const auto &statuses = m_mapper->getMappedPorts();
            if (code != eular::upnp::UpnpCode::OK || statuses.empty()) {
                printf("Failed to add port mapping, code: %d\n", code);
                finish(-1);
                return;
            }

            bool allOk = true;
            for (const auto &st : statuses) {
                const char *protoStr = (st.proto == eular::upnp::Protocol::TCP ? "TCP" : "UDP");
                if (st.status == eular::upnp::UpnpCode::OK) {
                    printf("Port mapping succeeded: %s:%u -> %s:%u (%s)\n",
                           st.externalIp.c_str(), st.externalPort,
                           st.internalIp.c_str(), st.internalPort,
                           protoStr);
                    printf("  External IP : %s\n", st.externalIp.c_str());
                    printf("  Internal IP : %s\n", st.internalIp.c_str());
                    printf("  Description : %s\n", st.description.c_str());
                } else {
                    printf("Port mapping failed: %u (%s), status %d\n", st.externalPort, protoStr, st.status);
                    allOk = false;
                }
            }
            finish(allOk ? 0 : -1);
        });
    }

    void finish(int exitCode)
    {
        m_exitCode = exitCode;
        m_loop->breakLoop();
    }

    ev::EventLoop *m_loop{};
    Action m_action{Action::Status};
    std::string m_interface;
    std::string m_url;
    std::vector<eular::upnp::MappedInfo> m_addTasks;
    std::vector<eular::upnp::UnMapInfo> m_delTasks;
    std::shared_ptr<bool> m_alive;
    std::unique_ptr<eular::upnp::GatewayDiscovery> m_discovery;
    std::unique_ptr<eular::upnp::Mapper> m_mapper;
    std::unique_ptr<eular::upnp::UnMapper> m_unmapper;
    std::unique_ptr<GatewayStatusFetcher> m_statusFetcher;
    int m_exitCode{0};
};

int main(int argc, char **argv)
{
    bool optStatus = false;
    bool optList = false;
    bool verbose = false;
    std::vector<std::string> optDelete;
    std::vector<std::string> optAdd;
    std::vector<std::string> optRedirect;
    std::vector<PortProto> ports;
    std::string optUrl;
    std::string optDesc = DEFAULT_DESCRIPTION;
    std::string interface;
    uint32_t mappingDuration = DEFAULT_DURATION;
    bool daemonMode = false;

    CLI::App app{"UPnP command-line client (libupnpev)"};
    app.add_flag("-s,--status", optStatus, "Query router/IGD connection status and external IP");
    app.add_flag("-l,--list", optList, "List all active port redirections on the router");
    app.add_flag("-v,--verbose", verbose, "Enable verbose debug log output");
    app.add_option("-d,--delete", optDelete, "Delete a port redirection: <ext_port> <TCP|UDP> or <ext_port>/<proto>")->expected(1, 2);
    app.add_option("-a,--add", optAdd, "Add port redirection: <internal_ip> <in_port> <ext_port> <TCP|UDP> [duration] [desc]")->expected(4, 6);
    app.add_option("-r,--redirect", optRedirect, "Redirect local port: <in_port> [ext_port] <TCP|UDP> [duration] [desc]")->expected(2, 5);
    app.add_option("-p,--port", ports, "Legacy mapping format: exPort:inPort/Proto[/Description]");
    app.add_option("-e,--desc", optDesc, "Description for port redirection (default: '" DEFAULT_DESCRIPTION "')");
    app.add_option("-u,--url", optUrl, "Specify root description XML URL (bypasses SSDP discovery)");
    app.add_option("-i,--interface", interface, "Restrict discovery to one network interface or local IPv4 address");
    std::string durationDesc = "Default mapping duration in seconds (default: " + std::to_string(DEFAULT_DURATION) + ")";
    app.add_option("--duration", mappingDuration, durationDesc);
    std::string timeoutDesc = "Discovery and health-check interval in milliseconds for daemon mode (default: " + std::to_string(g_checkTimeout) + " ms)";
    app.add_option("-t,--timeout", g_checkTimeout, timeoutDesc);
    app.add_flag("--daemon", daemonMode, "Run in persistent daemon mode with periodic renewal");

    CLI11_PARSE(app, argc, argv);

#if defined(UPNP_ENABLE_LOG)
    LogSetLevel(verbose ? LEVEL_DEBUG : LEVEL_WARN);
#endif

    int actionCount = (optStatus ? 1 : 0) + (optList ? 1 : 0) +
                      (!optDelete.empty() ? 1 : 0) + (!optAdd.empty() ? 1 : 0) +
                      (!optRedirect.empty() ? 1 : 0);

    if (actionCount > 1) {
        printf("Error: Multiple actions specified. Please select only one of -s, -l, -d, -a, -r.\n");
        return -1;
    }

    ev::EventLoop loop;

    if (optStatus) {
        OneShotRunner runner(&loop, OneShotRunner::Action::Status, interface, optUrl, {}, {});
        runner.start();
        loop.dispatch(0x04);
        return runner.exitCode();
    }

    if (optList) {
        OneShotRunner runner(&loop, OneShotRunner::Action::List, interface, optUrl, {}, {});
        runner.start();
        loop.dispatch(0x04);
        return runner.exitCode();
    }

    if (!optDelete.empty()) {
        uint16_t extPort = 0;
        eular::upnp::Protocol proto = eular::upnp::Protocol::TCP;
        if (!ParseDeleteArgs(optDelete, extPort, proto)) {
            printf("Invalid arguments for -d/--delete. Format: <ext_port> <TCP|UDP> (e.g. 8080 TCP or 8080/TCP)\n");
            return -1;
        }
        std::vector<eular::upnp::UnMapInfo> delTasks;
        delTasks.push_back({proto, extPort, "", eular::upnp::UpnpCode::OK});
        OneShotRunner runner(&loop, OneShotRunner::Action::Delete, interface, optUrl, {}, std::move(delTasks));
        runner.start();
        loop.dispatch(0x04);
        return runner.exitCode();
    }

    if (!optAdd.empty()) {
        std::string ip;
        uint16_t inPort = 0, exPort = 0;
        eular::upnp::Protocol proto = eular::upnp::Protocol::TCP;
        uint32_t duration = mappingDuration;
        std::string desc = optDesc;
        if (!ParseAddArgs(optAdd, ip, inPort, exPort, proto, duration, desc, mappingDuration, optDesc)) {
            printf("Invalid arguments for -a/--add. Format: <internal_ip> <in_port> <ext_port> <TCP|UDP> [duration] [desc]\n");
            return -1;
        }
        std::vector<eular::upnp::MappedInfo> addTasks;
        addTasks.push_back({proto, inPort, exPort, duration, desc, ip});

        if (daemonMode) {
            UpnpcController controller(&loop, std::move(addTasks), interface, g_checkTimeout, optUrl);
            controller.start();
            return loop.dispatch(0x04) < 0 ? -1 : 0;
        } else {
            OneShotRunner runner(&loop, OneShotRunner::Action::Add, interface, optUrl, std::move(addTasks), {});
            runner.start();
            loop.dispatch(0x04);
            return runner.exitCode();
        }
    }

    if (!optRedirect.empty()) {
        uint16_t inPort = 0, exPort = 0;
        eular::upnp::Protocol proto = eular::upnp::Protocol::TCP;
        uint32_t duration = mappingDuration;
        std::string desc = optDesc;
        if (!ParseRedirectArgs(optRedirect, inPort, exPort, proto, duration, desc, mappingDuration, optDesc)) {
            printf("Invalid arguments for -r/--redirect. Format: <in_port> [ext_port] <TCP|UDP> [duration] [desc]\n");
            return -1;
        }
        std::vector<eular::upnp::MappedInfo> addTasks;
        addTasks.push_back({proto, inPort, exPort, duration, desc, ""});

        if (daemonMode) {
            UpnpcController controller(&loop, std::move(addTasks), interface, g_checkTimeout, optUrl);
            controller.start();
            return loop.dispatch(0x04) < 0 ? -1 : 0;
        } else {
            OneShotRunner runner(&loop, OneShotRunner::Action::Add, interface, optUrl, std::move(addTasks), {});
            runner.start();
            loop.dispatch(0x04);
            return runner.exitCode();
        }
    }

    // Legacy -p / persistent mode handling
    if (!ports.empty()) {
        std::vector<eular::upnp::MappedInfo> mappedInfos;
        for (const auto &portProto : ports) {
            if (portProto.inPort <= 0 || portProto.inPort > 65535 ||
                portProto.exPort <= 0 || portProto.exPort > 65535) {
                printf("Invalid port range: external=%d internal=%d\n", portProto.exPort, portProto.inPort);
                return -1;
            }
            mappedInfos.push_back({portProto.proto == "UDP" ? eular::upnp::Protocol::UDP : eular::upnp::Protocol::TCP,
                                   static_cast<uint16_t>(portProto.inPort), static_cast<uint16_t>(portProto.exPort),
                                   mappingDuration, portProto.description});
        }

        if (g_checkTimeout == 0) {
            printf("--timeout must be greater than zero.\n");
            return -1;
        }

        UpnpcController controller(&loop, std::move(mappedInfos), interface, g_checkTimeout, optUrl);
        controller.start();
        return loop.dispatch(0x04) < 0 ? -1 : 0;
    }

    // No actions or ports provided, show help
    std::cout << app.help() << std::endl;
    return 0;
}
