#include "catch.hpp"

#include <event/loop.h>
#include <upnp/gateway_discovery.h>
#include <upnp/mapper.h>
#include <upnp/unmapper.h>

TEST_CASE("Async objects can be destroyed before event loop dispatch", "[lifetime]")
{
    ev::EventLoop loop;

    {
        eular::upnp::GatewayDiscovery discovery(&loop);
        discovery.discover({"127.0.0.1"}, [] (int32_t) {});
    }

    {
        eular::upnp::GatewayInfo gateway;
        gateway.services.push_back({"http://127.0.0.1:1/control", "urn:schemas-upnp-org:service:WANIPConnection:1"});
        gateway.paths.push_back({"127.0.0.1", ""});
        eular::upnp::Mapper mapper(&loop, gateway);
        mapper.mapPorts({}, [] (int32_t) {});
    }

    {
        eular::upnp::UnMapper unmapper(&loop, [] (eular::upnp::UnMapper *, int32_t) {});
        unmapper.setControlUrl("http://127.0.0.1:1/control");
        unmapper.setServiceType("urn:schemas-upnp-org:service:WANIPConnection:1");
        unmapper.cleanMappedPorts(std::vector<eular::upnp::UnMapInfo>{});
    }

    REQUIRE(loop.dispatch(0x02) >= 0);
}
