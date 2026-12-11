/*************************************************************************
    > File Name: example_mapper.cc
    > Author: hsz
    > Brief:
    > Created Time: 2025年09月29日 星期一 14时44分06秒
 ************************************************************************/

#include <string>

#include <cstdio>
#include <cstring>
#include <memory>
#include <vector>

#if defined(_WIN32) || defined(_WIN64)
#include <winsock2.h>
#include <iphlpapi.h>
#include <ws2tcpip.h>
#pragma comment(lib, "iphlpapi.lib")
#pragma comment(lib, "ws2_32.lib")
#else
#include <net/if.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <arpa/inet.h>
#include <unistd.h>
#endif

#include <event/loop.h>
#include <event/poll.h>

#include <utils/CLI11.hpp>

#include <upnp/mapper.h>
#include <upnp/gateway_discovery.h>
#include <upnp/unmapper.h>

// http://192.0.2.1:12345/upnp/control
// urn:schemas-upnp-org:service:WANPPPConnection:1
void UnMapPorts(ev::EventLoop &loop, const eular::upnp::MappingStatus &status)
{
    printf("ControlUrl: %s, ServiceType: %s\n", status.controlUrl.c_str(), status.serviceType.c_str());
    eular::upnp::UnMapper *unmapper = nullptr;
    unmapper = new eular::upnp::UnMapper(&loop, [&loop] (eular::upnp::UnMapper *unmapper, int32_t code) {
        if (code == eular::upnp::UpnpCode::OK) {
            const auto &mappedPorts = unmapper->getMappedPorts();
            for (auto it = mappedPorts.begin(); it != mappedPorts.end(); ++it) {
                printf("%d\t%s\t%5u->%s:%-5u (Description: %-20s, LeaseTime: %u)\n",
                    it->first,
                    it->second.proto == eular::upnp::Protocol::TCP ? "TCP" : "UDP",
                    it->second.externalPort,
                    it->second.internalIp.c_str(),
                    it->second.internalPort,
                    it->second.description.c_str(),
                    (uint32_t)it->second.duration);
            }
        } else {
            printf("UnMapper fail, code: %d\n", code);
        }

        loop.breakLoop();
        delete unmapper; // 释放UnMapper对象, 必须在breakLoop之后
    });

    unmapper->cleanMappedPorts(std::vector<eular::upnp::MappingStatus>{status});
}

int main(int argc, char **argv)
{
    std::string interface;
    CLI::App app{"UPnP mapper example"};
    app.add_option("-i,--interface", interface, "Network interface or IP to bind");

    try {
        app.parse(argc, argv);
    } catch (const CLI::ParseError &e) {
        return app.exit(e);
    }

    // 获取指定网卡的 IPv4 地址并覆盖 interface 变量
    if (!interface.empty()) {
#if defined(_WIN32) || defined(_WIN64)
        // Windows users can pass a local IPv4 address directly. Interface-name
        // lookup is handled by upnpc.cc; keep this example simple.
        printf("Using interface/IP argument: %s\n", interface.c_str());
#else
        printf("Getting IP address for interface: %s\n", interface.c_str());
        int sock = ::socket(AF_INET, SOCK_DGRAM, 0);
        if (sock < 0) {
            perror("socket");
            return 1;
        }

        struct ifreq ifr;
        std::memset(&ifr, 0, sizeof(ifr));
        std::strncpy(ifr.ifr_name, interface.c_str(), IFNAMSIZ - 1);

        if (ioctl(sock, SIOCGIFADDR, &ifr) == 0 &&
            ifr.ifr_addr.sa_family == AF_INET) {
            auto *addr_in = reinterpret_cast<struct sockaddr_in *>(&ifr.ifr_addr);
            const char *ip = inet_ntoa(addr_in->sin_addr);
            if (ip) {
                interface = ip;
            }
        } else {
            perror("ioctl(SIOCGIFADDR)");
            ::close(sock);
            return 1;
        }

        ::close(sock);
        printf("Using IP address: %s\n", interface.c_str());
#endif
    }

    ev::EventLoop loop;
    // eular::upnp::MappingStatus status;
    // status.controlUrl = "http://192.0.2.1:12345/upnp/control";
    // status.serviceType = "urn:schemas-upnp-org:service:WANPPPConnection:1";
    // UnMapPorts(loop, status);
    if (interface.empty()) {
        printf("Please specify a network interface or local IPv4 address with --interface.\n");
        return 1;
    }
    std::vector<eular::upnp::MappedInfo> mappedInfos;
    mappedInfos.emplace_back(eular::upnp::MappedInfo{eular::upnp::Protocol::TCP, 52345, 52345, 60, "TCP@upnp example"});
    std::unique_ptr<eular::upnp::GatewayDiscovery> discovery(new eular::upnp::GatewayDiscovery(&loop));
    std::unique_ptr<eular::upnp::Mapper> mapper;
    discovery->discover({interface}, [&loop, &discovery, &mapper, &mappedInfos] (int32_t code) {
        if (code != eular::upnp::UpnpCode::OK || discovery->gateways().empty()) {
            printf("Discovery fail, code: %d\n", code);
            loop.breakLoop();
            return;
        }
        mapper.reset(new eular::upnp::Mapper(&loop, discovery->gateways().front()));
        mapper->mapPorts(mappedInfos, [&loop, &mapper] (int32_t mapCode) {
            if (mapCode != eular::upnp::UpnpCode::OK || mapper->getMappedPorts().empty()) {
                printf("Mapper fail, code: %d\n", mapCode);
                loop.breakLoop();
                return;
            }
            const auto &statuses = mapper->getMappedPorts();
            printf("Mapper success: %u->%s:%u via %s\n", statuses[0].externalPort,
                   statuses[0].internalIp.c_str(), statuses[0].internalPort,
                   statuses[0].path.interfaceName.c_str());
            UnMapPorts(loop, statuses[0]);
        });
    });

    loop.dispatch(0x04); // 0x4
    return 0;
}
