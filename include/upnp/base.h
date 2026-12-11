/*************************************************************************
    > File Name: base.h
    > Author: hsz
    > Brief:
    > Created Time: 2025年09月24日 星期三 17时03分51秒
 ************************************************************************/

#ifndef __UPNP_BASE_H__
#define __UPNP_BASE_H__

#include <string>
#include <vector>

#include <upnp/code.h>

namespace eular {
namespace upnp {
enum class Protocol {
    TCP,
    UDP,
};

// A local route on which an IGD was discovered.
struct GatewayPath {
    std::string localIp;
    std::string interfaceName;
};

struct GatewayService {
    std::string controlUrl;
    std::string serviceType;
};

// A validated IGD description.  Paths are ordered as supplied to discovery.
struct GatewayInfo {
    std::string location;
    std::string udn;
    std::vector<GatewayService> services;
    std::vector<GatewayPath> paths;
    GatewayService cif;
};

struct MappedInfo {
    Protocol        proto{Protocol::TCP};          // 协议
    uint16_t        internalPort{0};   // 内部端口
    uint16_t        externalPort{0};   // 外部端口
    uint32_t        duration{0};       // 租期
    std::string     description{};    // 描述
    std::string     internalIp{};     // 内部目标IP (可选, 为空则默认为探测到的本机IP)
    bool            renewExisting{false}; // Refresh an existing matching mapping's lease.

    MappedInfo() = default;
    MappedInfo(Protocol p, uint16_t inPort, uint16_t exPort, uint32_t dur = 0,
               std::string desc = "", std::string ip = "")
        : proto(p), internalPort(inPort), externalPort(exPort),
          duration(dur), description(std::move(desc)), internalIp(std::move(ip)) {}
};

struct UnMapInfo
{
    Protocol        proto;
    uint16_t        externalPort;
    std::string     description;

    UpnpCode        status;
    std::string     internalIp{};
    uint16_t        internalPort{0};
};

struct MappingStatus {
    UpnpCode    status;

    std::string controlUrl;
    std::string serviceType;
    std::string externalIp;
    std::string internalIp;
    std::string description;
    GatewayPath path;

    Protocol    proto;
    uint16_t    externalPort;
    uint16_t    internalPort;
};

struct MappedPortEntry
{
    Protocol    proto;
    uint16_t    externalPort;
    uint16_t    internalPort;
    uint64_t    duration;
    std::string internalIp;
    std::string description;
};

}
}

#endif // __UPNP_BASE_H__
