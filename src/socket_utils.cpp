/*************************************************************************
    > File Name: socket_utils.cpp
    > Author: hsz
    > Brief:
    > Created Time: 2025年09月10日 星期三 17时00分08秒
 ************************************************************************/

#include "socket_utils.h"

#include <string.h>
#include <errno.h>
#include <string>
#include <algorithm>

#if defined(_WIN32)
#include <winsock2.h>
#include <ws2ipdef.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>
using socklen_compat_t = int;
#else
#include <ifaddrs.h>
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <net/if.h>
#include <netinet/tcp.h>
#include <sys/types.h>
#include <unistd.h>
#include <fcntl.h>
using socklen_compat_t = socklen_t;
#endif

static int InetPtonCompat(int family, const char *src, void *dst)
{
#if defined(_WIN32)
    return InetPtonA(family, src, dst);
#else
    return inet_pton(family, src, dst);
#endif
}

static const char *InetNtopCompat(int family, const void *src, char *dst, size_t size)
{
#if defined(_WIN32)
    return InetNtopA(family, const_cast<void *>(src), dst, static_cast<DWORD>(size));
#else
    return inet_ntop(family, src, dst, size);
#endif
}

bool eular::upnp::EnsureSocketRuntime()
{
#if defined(_WIN32) && !defined(UPNPEV_EXTERNAL_WINSOCK)
    struct WinsockRuntime {
        WSADATA wsaData{};
        int result;
        WinsockRuntime() : result(WSAStartup(MAKEWORD(2, 2), &wsaData)) {}
        ~WinsockRuntime() { if (result == 0) WSACleanup(); }
    };
    static WinsockRuntime runtime;
    return runtime.result == 0;
#else
    return true;
#endif
}

int32_t eular::upnp::SetBroadcast(socket_t socket, bool enable)
{
    int32_t flag = enable ? 1 : 0;
    return ::setsockopt(socket, SOL_SOCKET, SO_BROADCAST, (const char*)&flag, sizeof(flag));
}

int32_t eular::upnp::SetMulticastTTL(socket_t socket, uint8_t ttl)
{
    return ::setsockopt(socket, IPPROTO_IP, IP_MULTICAST_TTL, (const char*)&ttl, sizeof(ttl));
}

int32_t eular::upnp::SetMulticastInterface(socket_t socket, const std::string &localAddress)
{
    if (localAddress.empty()) {
        return 0;
    }

    in_addr address {};
    if (InetPtonCompat(AF_INET, localAddress.c_str(), &address) != 1) {
        return -1;
    }
    return ::setsockopt(socket, IPPROTO_IP, IP_MULTICAST_IF,
                        reinterpret_cast<const char *>(&address), sizeof(address));
}

int32_t eular::upnp::SetReuseAddr(socket_t socket, bool enable)
{
    int32_t flag = enable ? 1 : 0;
    return ::setsockopt(socket, SOL_SOCKET, SO_REUSEADDR, (const char*)&flag, sizeof(flag));
}

int32_t eular::upnp::SetNonBlock(socket_t socket, bool enable)
{
#ifdef _WIN32
    u_long flag = 1;
    return ioctlsocket(socket, FIONBIO, &flag);
#else
    int32_t flag = fcntl(socket, F_GETFL, 0);
    return fcntl(socket, F_SETFL, flag | O_NONBLOCK);
#endif
}

int32_t eular::upnp::SetBindDevice(socket_t socket, const char *nic)
{
    if (nic == nullptr) {
        return 0;
    }
    auto nic_name_size = strlen(nic);
    if (nic_name_size == 0) {
        return 0;
    }
#if defined(__linux__) && defined(SO_BINDTODEVICE)
    struct ifreq ifr {};
    if (nic_name_size > IFNAMSIZ) {
        nic_name_size = IFNAMSIZ;
    }
    memcpy(ifr.ifr_name, nic, nic_name_size);
    return ::setsockopt(socket, SOL_SOCKET, SO_BINDTODEVICE, (char*)&ifr, sizeof(ifr));
#elif (defined(__APPLE__) || defined(__FreeBSD__) || defined(__NetBSD__) || defined(__OpenBSD__)) && defined(IP_BOUND_IF)
    unsigned int index = if_nametoindex(nic);
    if (index == 0) {
        return -1;
    }
    return ::setsockopt(socket, IPPROTO_IP, IP_BOUND_IF,
                        reinterpret_cast<const char *>(&index), sizeof(index));
#elif defined(_WIN32) && defined(IP_UNICAST_IF)
    unsigned long index = if_nametoindex(nic);
    if (index == 0) {
        return -1;
    }
    index = htonl(index);
    return ::setsockopt(socket, IPPROTO_IP, IP_UNICAST_IF,
                        reinterpret_cast<const char *>(&index), sizeof(index));
#else
    (void)socket;
    return 0;
#endif
}

static bool IsVirtualOrFilteredInterface(const std::string &name)
{
    static const char *prefixes[] = {
        // 容器与虚拟接口
        "docker", "veth", "br-", "virbr", "vmnet", "vboxnet", "cni", "flannel", "calico",
        // VPN 与隧道
        "tun", "tap", "utun", "ppp", "ipsec", "wg", "tailscale",
        // Apple 专有直连
        "awdl", "llw", "anpi", "bridge",
        // 移动端蜂窝移动网络 (Cellular / Mobile Data)
        "rmnet", "ccmni", "pdp", "wwan",
        nullptr
    };
    for (int i = 0; prefixes[i]; ++i) {
        size_t len = strlen(prefixes[i]);
        if (name.compare(0, len, prefixes[i]) == 0) {
            return true;
        }
    }
    return false;
}

static int GetInterfacePriority(const std::string &name, int ifType = 0)
{
#if defined(_WIN32)
    if (ifType == 6 /* IF_TYPE_ETHERNET_CSMACD */) {
        return 100;
    }
    if (ifType == 71 /* IF_TYPE_IEEE80211 */) {
        return 50;
    }
    return 10;
#else
    (void)ifType;
    // 有线以太网前缀
    static const char *ethPrefixes[] = { "eth", "eno", "enp", "ens", nullptr };
    for (int i = 0; ethPrefixes[i]; ++i) {
        if (name.compare(0, strlen(ethPrefixes[i]), ethPrefixes[i]) == 0) {
            return 100;
        }
    }
    // Apple 常见主接口 en0/en1 (en0 通常为以太网或主Wi-Fi)
    if (name == "en0") {
        return 90;
    }
    if (name == "en1") {
        return 70;
    }
    // Wi-Fi 常见前缀 (Linux / Android)
    static const char *wifiPrefixes[] = { "wlan", "wl", nullptr };
    for (int i = 0; wifiPrefixes[i]; ++i) {
        if (name.compare(0, strlen(wifiPrefixes[i]), wifiPrefixes[i]) == 0) {
            return 50;
        }
    }
    return 10;
#endif
}

bool eular::upnp::GetActiveIPv4Interfaces(std::vector<NetInterface> &interfaces, bool filterVirtual)
{
    interfaces.clear();
    struct PrioritizedInterface {
        NetInterface iface;
        int priority = 0;
    };
    std::vector<PrioritizedInterface> items;
#if defined(_WIN32)
    ULONG size = 0;
    if (GetAdaptersAddresses(AF_INET, GAA_FLAG_INCLUDE_PREFIX, nullptr, nullptr, &size) != ERROR_BUFFER_OVERFLOW) {
        return false;
    }
    std::vector<unsigned char> buffer(size);
    auto *adapters = reinterpret_cast<IP_ADAPTER_ADDRESSES *>(buffer.data());
    if (GetAdaptersAddresses(AF_INET, GAA_FLAG_INCLUDE_PREFIX, nullptr, adapters, &size) != NO_ERROR) {
        return false;
    }
    for (auto *adapter = adapters; adapter != nullptr; adapter = adapter->Next) {
        if (adapter->OperStatus != IfOperStatusUp || adapter->IfType == IF_TYPE_SOFTWARE_LOOPBACK) {
            continue;
        }
        // 过滤移动蜂窝网络 (WWAN)
        if (filterVirtual && (adapter->IfType == IF_TYPE_WWANPP || adapter->IfType == IF_TYPE_WWANPP2 || adapter->IfType == IF_TYPE_PPP)) {
            continue;
        }
        std::string name = adapter->AdapterName ? adapter->AdapterName : "";
        if (filterVirtual && IsVirtualOrFilteredInterface(name)) {
            continue;
        }
        int priority = GetInterfacePriority(name, adapter->IfType);
        for (auto *address = adapter->FirstUnicastAddress; address != nullptr; address = address->Next) {
            if (address->Address.lpSockaddr->sa_family != AF_INET) {
                continue;
            }
            char text[INET_ADDRSTRLEN] = {};
            const auto *ipv4 = reinterpret_cast<const sockaddr_in *>(address->Address.lpSockaddr);
            if (InetNtopCompat(AF_INET, &ipv4->sin_addr, text, sizeof(text)) != nullptr) {
                if (strcmp(text, "127.0.0.1") != 0 && strncmp(text, "169.254.", 8) != 0) {
                    items.push_back({{name, text}, priority});
                }
            }
        }
    }
#else
    ifaddrs *ifaddrList = nullptr;
    if (getifaddrs(&ifaddrList) != 0) {
        return false;
    }
    for (ifaddrs *item = ifaddrList; item != nullptr; item = item->ifa_next) {
        if (item->ifa_addr == nullptr || item->ifa_addr->sa_family != AF_INET) {
            continue;
        }
        if ((item->ifa_flags & IFF_UP) == 0 || (item->ifa_flags & IFF_LOOPBACK) != 0) {
            continue;
        }
        std::string name = item->ifa_name ? item->ifa_name : "";
        if (filterVirtual && IsVirtualOrFilteredInterface(name)) {
            continue;
        }
        int priority = GetInterfacePriority(name);
        char text[INET_ADDRSTRLEN] = {};
        const auto *ipv4 = reinterpret_cast<const sockaddr_in *>(item->ifa_addr);
        if (InetNtopCompat(AF_INET, &ipv4->sin_addr, text, sizeof(text)) != nullptr) {
            if (strcmp(text, "127.0.0.1") != 0 && strncmp(text, "169.254.", 8) != 0) {
                items.push_back({{name, text}, priority});
            }
        }
    }
    freeifaddrs(ifaddrList);
#endif
    if (items.empty() && filterVirtual) {
        return GetActiveIPv4Interfaces(interfaces, false);
    }

    // 按介质优先级降序排序 (有线以太网 > Wi-Fi > 其他)
    std::stable_sort(items.begin(), items.end(), [](const PrioritizedInterface &a, const PrioritizedInterface &b) {
        return a.priority > b.priority;
    });

    interfaces.reserve(items.size());
    for (auto &item : items) {
        interfaces.push_back(std::move(item.iface));
    }

    return !interfaces.empty();
}

bool eular::upnp::GetLocalAddressesForInterface(const std::string &interfaceName,
                                                 std::vector<std::string> &localAddresses)
{
    localAddresses.clear();
    std::vector<NetInterface> ifaces;
    if (!GetActiveIPv4Interfaces(ifaces, false)) {
        return false;
    }
    for (const auto &iface : ifaces) {
        if (iface.name == interfaceName) {
            localAddresses.push_back(iface.ip);
        }
    }
    return !localAddresses.empty();
}

bool eular::upnp::GetInterfaceNameForAddress(const std::string &localAddress, std::string &interfaceName)
{
    interfaceName.clear();
#if defined(_WIN32)
    (void)localAddress;
    return false;
#else
    in_addr target {};
    if (InetPtonCompat(AF_INET, localAddress.c_str(), &target) != 1) {
        return false;
    }

    ifaddrs *interfaces = nullptr;
    if (getifaddrs(&interfaces) != 0) {
        return false;
    }
    for (ifaddrs *item = interfaces; item != nullptr; item = item->ifa_next) {
        if (item->ifa_addr == nullptr || item->ifa_addr->sa_family != AF_INET) {
            continue;
        }
        const sockaddr_in *address = reinterpret_cast<const sockaddr_in *>(item->ifa_addr);
        if (address->sin_addr.s_addr == target.s_addr) {
            interfaceName = item->ifa_name;
            break;
        }
    }
    freeifaddrs(interfaces);
    return !interfaceName.empty();
#endif
}

bool eular::upnp::GetLocalAddressForRemote(const std::string &remoteHost, uint16_t remotePort, std::string &localAddress)
{
    localAddress.clear();

    if (!EnsureSocketRuntime()) {
        return false;
    }

    socket_t fd = ::socket(AF_INET, SOCK_DGRAM, 0);
    if (fd == INVALID_SOCKET) {
        return false;
    }

    sockaddr_in remote {};
    remote.sin_family = AF_INET;
    remote.sin_port = htons(remotePort);
    if (InetPtonCompat(AF_INET, remoteHost.c_str(), &remote.sin_addr) != 1) {
        CloseSocket(fd);
        return false;
    }

    if (::connect(fd, reinterpret_cast<sockaddr *>(&remote), sizeof(remote)) != 0) {
        CloseSocket(fd);
        return false;
    }

    sockaddr_in local {};
    socklen_compat_t localLen = sizeof(local);
    if (::getsockname(fd, reinterpret_cast<sockaddr *>(&local), &localLen) != 0) {
        CloseSocket(fd);
        return false;
    }

    char buffer[INET_ADDRSTRLEN] = {0};
    if (InetNtopCompat(AF_INET, &local.sin_addr, buffer, sizeof(buffer)) == nullptr) {
        CloseSocket(fd);
        return false;
    }

    CloseSocket(fd);
    localAddress = buffer;
    return !localAddress.empty() && localAddress != "0.0.0.0";
}

int32_t eular::upnp::CloseSocket(socket_t socket)
{
#ifdef _WIN32
    return closesocket(socket);
#else
    return close(socket);
#endif
}

int32_t eular::upnp::GetSocketError()
{
#if defined(_WIN32)
    return WSAGetLastError();
#else
    return errno;
#endif
}

bool eular::upnp::ParseHttpHostPort(const std::string &url, std::string &host, uint16_t &port)
{
    host.clear();
    port = 80;

    const std::string prefix = "http://";
    if (url.compare(0, prefix.size(), prefix) != 0) {
        return false;
    }

    size_t hostBegin = prefix.size();
    size_t hostEnd = url.find('/', hostBegin);
    std::string authority = url.substr(hostBegin, hostEnd == std::string::npos ? std::string::npos : hostEnd - hostBegin);
    if (authority.empty()) {
        return false;
    }

    size_t portPos = authority.rfind(':');
    if (portPos != std::string::npos) {
        std::string portText = authority.substr(portPos + 1);
        char *end = nullptr;
        unsigned long parsedPort = std::strtoul(portText.c_str(), &end, 10);
        if (end == portText.c_str() || *end != '\0' || parsedPort == 0 || parsedPort > 65535) {
            return false;
        }
        port = static_cast<uint16_t>(parsedPort);
        authority.resize(portPos);
    }

    if (authority.empty()) {
        return false;
    }

    host = authority;
    return true;
}
