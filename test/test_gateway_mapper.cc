#include "catch.hpp"
#include "mock_upnp_server.h"

#include <event/loop.h>
#include <event/timer.h>
#include <upnp/gateway_discovery.h>
#include <upnp/mapper.h>
#include <upnp/unmapper.h>
#include <chrono>

TEST_CASE("GatewayDiscovery shares one deadline across interfaces", "[gateway-discovery]")
{
    ev::EventLoop loop;
    eular::upnp::GatewayDiscovery discovery(&loop);
    discovery.setDiscoverTimeout(300);
    int callbacks = 0;
    const auto start = std::chrono::steady_clock::now();
    discovery.discover({"127.0.0.1", "127.0.0.1", "127.0.0.1"}, [&] (int32_t) {
        ++callbacks;
        loop.breakLoop();
    });
    REQUIRE(loop.dispatch() >= 0);
    const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - start).count();
    REQUIRE(callbacks == 1);
    REQUIRE(elapsed < 750);
    REQUIRE(loop.dispatch(0x02) >= 0);
    REQUIRE(callbacks == 1);
}

TEST_CASE("GatewayDiscovery completes empty scans", "[gateway-discovery]")
{
    ev::EventLoop loop;
    eular::upnp::GatewayDiscovery discovery(&loop);
    int32_t result = eular::upnp::UpnpCode::OK;
    bool called = false;

    discovery.discover({}, [&result, &called] (int32_t code) {
        called = true;
        result = code;
    });

    REQUIRE(called);
    REQUIRE(result == eular::upnp::UpnpCode::DescriptionNotFound);
    REQUIRE(discovery.gateways().empty());
}

TEST_CASE("GatewayDiscovery completes promptly when all addresses fail", "[gateway-discovery]")
{
    ev::EventLoop loop;
    eular::upnp::GatewayDiscovery discovery(&loop);
    discovery.setDiscoverTimeout(2000);
    int callbacks = 0;
    int32_t result = eular::upnp::UpnpCode::OK;
    const auto start = std::chrono::steady_clock::now();
    discovery.discover({"invalid-address", "another-invalid-address"}, [&](int32_t code) {
        ++callbacks;
        result = code;
        loop.breakLoop();
    });
    REQUIRE(loop.dispatch() >= 0);
    const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - start).count();
    REQUIRE(callbacks == 1);
    REQUIRE(result == eular::upnp::UpnpCode::InvalidInternalIP);
    REQUIRE(elapsed < 1000);
}

TEST_CASE("Mapper maps a validated gateway without discovery", "[gateway-mapper]")
{
    MockUpnpServer server;
    if (!server.start()) {
        WARN("Mock UPnP server could not bind a local TCP socket; skipping this environment-dependent mock test");
        return;
    }

    eular::upnp::GatewayInfo gateway;
    gateway.location = server.rootUrl();
    gateway.services.push_back({server.rootUrl(), "urn:schemas-upnp-org:service:WANIPConnection:1"});
    gateway.services.push_back({server.controlUrl(), "urn:schemas-upnp-org:service:WANIPConnection:1"});
    gateway.paths.push_back(eular::upnp::GatewayPath{"127.0.0.1", ""});

    ev::EventLoop loop;
    ev::EventTimer timeout;
    eular::upnp::Mapper mapper(&loop, gateway);
    int32_t result = eular::upnp::UpnpCode::RequestFail;
    bool called = false;

    timeout.reset(loop.loop(), [&loop] { loop.breakLoop(); });
    timeout.start(1000);
    mapper.mapPorts({eular::upnp::MappedInfo{eular::upnp::Protocol::TCP, 4566, 4566, 60, "gateway test"}},
                    [&loop, &result, &called] (int32_t code) {
                        called = true;
                        result = code;
                        loop.breakLoop();
                    });

    REQUIRE(loop.dispatch() >= 0);
    REQUIRE(called);
    REQUIRE(result == eular::upnp::UpnpCode::OK);
    REQUIRE(server.hasMapping("TCP", 4566));
    REQUIRE(mapper.getMappedPorts().size() == 1);
    REQUIRE(mapper.getMappedPorts()[0].internalIp == "127.0.0.1");
    REQUIRE(mapper.getMappedPorts()[0].controlUrl == server.controlUrl());
    REQUIRE(mapper.getMappedPorts()[0].serviceType == gateway.services[1].serviceType);
    REQUIRE(mapper.getMappedPorts()[0].path.localIp == "127.0.0.1");

    eular::upnp::MappedInfo renewal{eular::upnp::Protocol::TCP, 4566, 4566, 120, "gateway test"};
    renewal.renewExisting = true;
    bool renewed = false;
    timeout.start(1000);
    mapper.mapPorts({renewal}, [&loop, &renewed] (int32_t code) {
        renewed = code == eular::upnp::UpnpCode::OK;
        loop.breakLoop();
    });
    REQUIRE(loop.dispatch() >= 0);
    REQUIRE(renewed);
    REQUIRE(server.mappingDuration("TCP", 4566) == 120);

    server.removeMapping("TCP", 4566);
    bool recreated = false;
    renewal.renewExisting = false;
    timeout.start(1000);
    mapper.mapPorts({renewal}, [&loop, &recreated] (int32_t code) {
        recreated = code == eular::upnp::UpnpCode::OK;
        loop.breakLoop();
    });
    REQUIRE(loop.dispatch() >= 0);
    REQUIRE(recreated);
    REQUIRE(server.hasMapping("TCP", 4566));

    // Another host taking over the same port must not be deleted on shutdown.
    server.addMapping({"TCP", 4566, 4566, 120, "127.0.0.2", "gateway test"});
    bool checked = false;
    eular::upnp::UnMapper ownershipCheck(&loop, [&loop, &checked] (eular::upnp::UnMapper *, int32_t code) {
        checked = code == eular::upnp::UpnpCode::OK;
        loop.breakLoop();
    });
    timeout.start(1000);
    ownershipCheck.cleanMappedPorts(mapper.getMappedPorts());
    REQUIRE(loop.dispatch() >= 0);
    REQUIRE(checked);
    REQUIRE(server.hasMapping("TCP", 4566));
    server.addMapping({"TCP", 4566, 4566, 120, "127.0.0.1", "gateway test"});

    bool deleted = false;
    eular::upnp::UnMapper unmapper(&loop, [&loop, &deleted] (eular::upnp::UnMapper *, int32_t code) {
        deleted = code == eular::upnp::UpnpCode::OK;
        loop.breakLoop();
    });
    timeout.start(1000);
    unmapper.cleanMappedPorts(mapper.getMappedPorts());
    REQUIRE(loop.dispatch() >= 0);
    REQUIRE(deleted);
    REQUIRE_FALSE(server.hasMapping("TCP", 4566));
}

TEST_CASE("Mapper does not replace a different host's mapping", "[gateway-mapper]")
{
    MockUpnpServer server;
    if (!server.start()) { WARN("Mock server unavailable"); return; }
    server.addMapping({"UDP", 4566, 4566, 60, "127.0.0.2", "same description"});
    eular::upnp::GatewayInfo gateway;
    gateway.services.push_back({server.controlUrl(), "urn:schemas-upnp-org:service:WANIPConnection:1"});
    gateway.paths.push_back({"127.0.0.1", ""});
    ev::EventLoop loop;
    ev::EventTimer timeout;
    timeout.reset(loop.loop(), [&loop] { loop.breakLoop(); });
    timeout.start(1000);
    eular::upnp::Mapper mapper(&loop, gateway);
    bool success = false;
    mapper.mapPorts({eular::upnp::MappedInfo{eular::upnp::Protocol::UDP, 4566, 4566, 60, "same description"}},
                    [&loop, &success](int32_t code) { success = code == eular::upnp::UpnpCode::OK; loop.breakLoop(); });
    REQUIRE(loop.dispatch() >= 0);
    REQUIRE(success);
    REQUIRE(server.hasMapping("UDP", 4566));
    REQUIRE(server.hasMapping("UDP", 4567));
}
