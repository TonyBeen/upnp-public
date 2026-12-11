/*************************************************************************
    > File Name: socket_utils.h
    > Author: hsz
    > Brief:
    > Created Time: 2025年09月10日 星期三 17时00分05秒
 ************************************************************************/

#ifndef __UPNP_SOCKET_UTILS_H__
#define __UPNP_SOCKET_UTILS_H__

#include <stdint.h>
#include <string>
#include <vector>
#include <event/base.h>

namespace eular {
namespace upnp {

struct NetInterface {
    std::string name;
    std::string ip;
};

bool EnsureSocketRuntime();

int32_t SetBroadcast(socket_t socket, bool enable);

int32_t SetMulticastTTL(socket_t socket, uint8_t ttl);

int32_t SetMulticastInterface(socket_t socket, const std::string &localAddress);

int32_t SetReuseAddr(socket_t socket, bool enable);

int32_t SetNonBlock(socket_t socket, bool enable);

int32_t SetBindDevice(socket_t socket, const char *nic);

bool GetActiveIPv4Interfaces(std::vector<NetInterface> &interfaces, bool filterVirtual = true);

bool GetInterfaceNameForAddress(const std::string &localAddress, std::string &interfaceName);

bool GetLocalAddressesForInterface(const std::string &interfaceName, std::vector<std::string> &localAddresses);

bool GetLocalAddressForRemote(const std::string &remoteHost, uint16_t remotePort, std::string &localAddress);

bool ParseHttpHostPort(const std::string &url, std::string &host, uint16_t &port);

int32_t CloseSocket(socket_t socket);

int32_t GetSocketError();

} // namespace upnp
} // namespace eular

#endif // __UPNP_SOCKET_UTILS_H__
