#include "catch.hpp"
#include "mock_upnp_server.h"

#include "socket_utils.h"

TEST_CASE("GetLocalAddressForRemote detects local source address", "[socket]")
{
    MockUpnpServer server;
    if (!server.start()) {
        WARN("Mock UPnP server could not bind a local TCP socket; skipping socket detection test");
        return;
    }

    std::string localAddress;
    REQUIRE(eular::upnp::GetLocalAddressForRemote("127.0.0.1", server.port(), localAddress));
    REQUIRE(localAddress == "127.0.0.1");
}
