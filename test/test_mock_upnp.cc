#include "catch.hpp"
#include "mock_upnp_server.h"

#include <event/loop.h>
#include <event/timer.h>
#include "../src/description.h"
#include <upnp/unmapper.h>

TEST_CASE("Description parses mock UPnP device description", "[mock-upnp]")
{
    MockUpnpServer server;
    if (!server.start()) {
        WARN("Mock UPnP server could not bind a local TCP socket; skipping this environment-dependent mock test");
        return;
    }

    ev::EventLoop loop;
    ev::EventTimer timeout;
    eular::upnp::Description description(&loop);
    int32_t result = eular::upnp::UpnpCode::RequestFail;

    timeout.reset(loop.loop(), [&loop, &result] {
        result = eular::upnp::UpnpCode::RequestFail;
        loop.breakLoop();
    });
    timeout.start(1000);

    description.start(server.rootUrl(), [&loop, &description, &result] {
        result = description.code();
        loop.breakLoop();
    });

    REQUIRE(loop.dispatch() >= 0);
    REQUIRE(result == eular::upnp::UpnpCode::OK);
    REQUIRE(description.getUDN() == "uuid:mock-upnp-gateway");
    REQUIRE(description.nextService());
    REQUIRE(description.getServiceType() == "urn:schemas-upnp-org:service:WANIPConnection:1");
    REQUIRE(description.getControlURL() == server.controlUrl());
}

TEST_CASE("UnMapper enumerates and deletes mappings from mock UPnP service", "[mock-upnp]")
{
    MockUpnpServer server;
    if (!server.start()) {
        WARN("Mock UPnP server could not bind a local TCP socket; skipping this environment-dependent mock test");
        return;
    }
    server.addMapping(MockUpnpServer::Mapping{"TCP", 40123, 50123, 60, "192.168.1.20", "delete-me"});
    server.addMapping(MockUpnpServer::Mapping{"UDP", 40124, 50124, 60, "192.168.1.21", "keep-me"});

    ev::EventLoop loop;
    ev::EventTimer timeout;
    eular::upnp::UnMapper unmapper(&loop, [&loop] (eular::upnp::UnMapper *, int32_t) {
        loop.breakLoop();
    });

    timeout.reset(loop.loop(), [&loop] { loop.breakLoop(); });
    timeout.start(1000);

    unmapper.setControlUrl(server.controlUrl());
    unmapper.setServiceType("urn:schemas-upnp-org:service:WANIPConnection:1");
    std::vector<eular::upnp::UnMapInfo> tasks;
    tasks.emplace_back(eular::upnp::UnMapInfo{eular::upnp::Protocol::TCP, 40123, "delete-me", eular::upnp::UpnpCode::OK});
    tasks.emplace_back(eular::upnp::UnMapInfo{eular::upnp::Protocol::TCP, 49999, "missing", eular::upnp::UpnpCode::OK});
    unmapper.cleanMappedPorts(tasks);

    REQUIRE(loop.dispatch() >= 0);

    const auto &status = unmapper.getTasksStatus();
    REQUIRE(status.size() == 2);
    REQUIRE(status[0].status == eular::upnp::UpnpCode::OK);
    REQUIRE(status[1].status == eular::upnp::UpnpCode::NotFound);
    REQUIRE_FALSE(server.hasMapping("TCP", 40123));
    REQUIRE(server.hasMapping("UDP", 40124));
}
