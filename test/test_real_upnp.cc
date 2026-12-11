#include "catch.hpp"

#include <cstdlib>
#include <memory>
#include <vector>

#include <event/loop.h>
#include <event/timer.h>
#include <upnp/gateway_discovery.h>
#include <upnp/mapper.h>

TEST_CASE("Real UPnP mapping works when explicitly enabled", "[real-upnp]")
{
    const char *ip = std::getenv("UPNPEV_REAL_UPNP_IP");
    if (ip == nullptr || ip[0] == '\0') {
        WARN("Set UPNPEV_REAL_UPNP_IP to run the real UPnP integration test");
        return;
    }

    uint16_t port = 54321;
    if (const char *portEnv = std::getenv("UPNPEV_REAL_UPNP_PORT")) {
        unsigned long parsed = std::strtoul(portEnv, nullptr, 10);
        if (parsed > 0 && parsed <= 65535) {
            port = static_cast<uint16_t>(parsed);
        }
    }

    ev::EventLoop loop;
    ev::EventTimer timeout;
    eular::upnp::GatewayDiscovery discovery(&loop);
    discovery.setDiscoverTimeout(3000);
    std::unique_ptr<eular::upnp::Mapper> mapper;

    bool called = false;
    int32_t result = eular::upnp::UpnpCode::RequestFail;
    std::vector<eular::upnp::MappedInfo> tasks;
    tasks.emplace_back(eular::upnp::MappedInfo{eular::upnp::Protocol::TCP, port, port, 60, "upnpev real test"});

    timeout.reset(loop.loop(), [&loop] { loop.breakLoop(); });
    timeout.start(12000);

    discovery.discover({ip}, [&loop, &discovery, &mapper, &tasks, &called, &result] (int32_t code) {
        if (code != eular::upnp::UpnpCode::OK || discovery.gateways().empty()) {
            called = true;
            result = code;
            loop.breakLoop();
            return;
        }
        mapper.reset(new eular::upnp::Mapper(&loop, discovery.gateways().front()));
        mapper->mapPorts(tasks, [&loop, &called, &result] (int32_t mapCode) {
            called = true;
            result = mapCode;
            loop.breakLoop();
        });
    });

    REQUIRE(loop.dispatch() >= 0);
    REQUIRE(called);
    REQUIRE(result == eular::upnp::UpnpCode::OK);
    REQUIRE(mapper != nullptr);
    REQUIRE_FALSE(mapper->getMappedPorts().empty());
}
