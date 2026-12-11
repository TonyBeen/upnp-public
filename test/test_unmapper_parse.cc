#include "catch.hpp"

#include <string>

#include <upnp/base.h>
#include <upnp/code.h>

namespace eular {
namespace upnp {
int32_t HttpResponseToMappedPortEntry(const std::string &response, MappedPortEntry &entry);
} // namespace upnp
} // namespace eular

using eular::upnp::HttpResponseToMappedPortEntry;
using eular::upnp::MappedPortEntry;
using eular::upnp::Protocol;
using eular::upnp::UpnpCode;

static constexpr int32_t kUpnpSpecifiedArrayIndexInvalid = 713;

static std::string MappingResponse(const std::string &externalPort,
                                   const std::string &internalPort,
                                   const std::string &leaseDuration)
{
    return
        "<?xml version=\"1.0\"?>"
        "<s:Envelope xmlns:s=\"http://schemas.xmlsoap.org/soap/envelope/\">"
        "<s:Body>"
        "<u:GetGenericPortMappingEntryResponse xmlns:u=\"urn:schemas-upnp-org:service:WANIPConnection:1\">"
        "<NewRemoteHost></NewRemoteHost>"
        "<NewExternalPort>" + externalPort + "</NewExternalPort>"
        "<NewProtocol>TCP</NewProtocol>"
        "<NewInternalPort>" + internalPort + "</NewInternalPort>"
        "<NewInternalClient>192.168.1.10</NewInternalClient>"
        "<NewEnabled>1</NewEnabled>"
        "<NewPortMappingDescription>unit-test</NewPortMappingDescription>"
        "<NewLeaseDuration>" + leaseDuration + "</NewLeaseDuration>"
        "</u:GetGenericPortMappingEntryResponse>"
        "</s:Body>"
        "</s:Envelope>";
}

TEST_CASE("HttpResponseToMappedPortEntry parses valid mapping response", "[unmapper]")
{
    MappedPortEntry entry;

    REQUIRE(HttpResponseToMappedPortEntry(MappingResponse("12345", "54321", "3600"), entry) == UpnpCode::OK);
    REQUIRE(entry.proto == Protocol::TCP);
    REQUIRE(entry.externalPort == 12345);
    REQUIRE(entry.internalPort == 54321);
    REQUIRE(entry.duration == 3600);
    REQUIRE(entry.internalIp == "192.168.1.10");
    REQUIRE(entry.description == "unit-test");
}

TEST_CASE("HttpResponseToMappedPortEntry rejects invalid numeric fields without throwing", "[unmapper]")
{
    MappedPortEntry entry;

    REQUIRE_NOTHROW(HttpResponseToMappedPortEntry(MappingResponse("abc", "54321", "3600"), entry));
    REQUIRE(HttpResponseToMappedPortEntry(MappingResponse("abc", "54321", "3600"), entry) == UpnpCode::InvalidXMLResponse);
    REQUIRE(HttpResponseToMappedPortEntry(MappingResponse("65536", "54321", "3600"), entry) == UpnpCode::InvalidXMLResponse);
    REQUIRE(HttpResponseToMappedPortEntry(MappingResponse("12345", "-1", "3600"), entry) == UpnpCode::InvalidXMLResponse);
    REQUIRE(HttpResponseToMappedPortEntry(MappingResponse("12345", "54321x", "3600"), entry) == UpnpCode::InvalidXMLResponse);
    REQUIRE(HttpResponseToMappedPortEntry(MappingResponse("12345", "54321", "-1"), entry) == UpnpCode::InvalidXMLResponse);
}

TEST_CASE("HttpResponseToMappedPortEntry handles UPnP error response", "[unmapper]")
{
    const std::string response =
        "<?xml version=\"1.0\"?>"
        "<s:Envelope xmlns:s=\"http://schemas.xmlsoap.org/soap/envelope/\">"
        "<s:Body><s:Fault><detail><UPnPError>"
        "<errorCode>" + std::to_string(kUpnpSpecifiedArrayIndexInvalid) + "</errorCode>"
        "<errorDescription>SpecifiedArrayIndexInvalid</errorDescription>"
        "</UPnPError></detail></s:Fault></s:Body>"
        "</s:Envelope>";

    MappedPortEntry entry;
    REQUIRE(HttpResponseToMappedPortEntry(response, entry) == kUpnpSpecifiedArrayIndexInvalid);

    const std::string response714 =
        "<?xml version=\"1.0\"?>"
        "<s:Envelope xmlns:s=\"http://schemas.xmlsoap.org/soap/envelope/\">"
        "<s:Body><s:Fault><detail><UPnPError>"
        "<errorCode>714</errorCode>"
        "<errorDescription>NoSuchEntryInArray</errorDescription>"
        "</UPnPError></detail></s:Fault></s:Body>"
        "</s:Envelope>";
    REQUIRE(HttpResponseToMappedPortEntry(response714, entry) == 714);
}
