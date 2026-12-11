#include "catch.hpp"

#include "http_util.h"

TEST_CASE("ParseResponseHead parses status and lower-case headers", "[http]")
{
    const char response[] =
        "HTTP/1.1 200 OK\r\n"
        "LOCATION: http://192.168.1.1/root.xml\r\n"
        "ST: upnp:rootdevice\r\n"
        "\r\n";

    uint32_t status = 0;
    http::HeaderMap headers;
    std::string version;

    REQUIRE(http::ParseResponseHead(response, sizeof(response) - 1, status, headers, &version));
    REQUIRE(status == 200);
    REQUIRE(version == "HTTP/1.1");
    REQUIRE(headers["location"] == "http://192.168.1.1/root.xml");
    REQUIRE(headers["st"] == "upnp:rootdevice");
}

TEST_CASE("ParseResponseHead rejects invalid input", "[http]")
{
    uint32_t status = 0;
    http::HeaderMap headers;

    REQUIRE_FALSE(http::ParseResponseHead(nullptr, 0, status, headers));
    REQUIRE_FALSE(http::ParseResponseHead("", 0, status, headers));
}
