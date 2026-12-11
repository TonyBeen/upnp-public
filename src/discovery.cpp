/*************************************************************************
    > File Name: upnp_discovery.cpp
    > Author: hsz
    > Brief:
    > Created Time: 2025年09月10日 星期三 14时44分37秒
 ************************************************************************/

#include "discovery.h"

#include <string.h>

#include <event2/util.h>
#include <event2/buffer.h>
#include <event2/http.h>

#if defined(_WIN32)
#include <winsock2.h>
#include <ws2ipdef.h>
#include <ws2tcpip.h>
using socklen_compat_t = int;
#else
#include <netinet/in.h>
#include <sys/socket.h>
#include <net/if.h>
#include <netinet/tcp.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <unistd.h>
using socklen_compat_t = socklen_t;
#endif

#include "upnp_logger.h"
#include "socket_utils.h"
#include "http_util.h"

#define LOG_TAG "UPNP Discovery"

#define SSDP_PORT 1900
#define SSDP_MCAST_ADDR "239.255.255.250"
#define XSTR(s) STR(s)
#define STR(s) #s

static const char *kDeviceLists[] = {
    "urn:schemas-upnp-org:device:InternetGatewayDevice:1",
    "urn:schemas-upnp-org:service:WANIPConnection:1",
    "urn:schemas-upnp-org:service:WANPPPConnection:1",
    "upnp:rootdevice",
    NULL
};

namespace eular {
namespace upnp {
Discovery::Discovery(ev::EventLoop *loop) :
    m_loop(loop),
    m_alive(std::make_shared<bool>(true))
{
    std::weak_ptr<bool> alive = m_alive;
    m_delayDiscovery.reset(loop->loop(), [this, alive] () {
        auto flag = alive.lock();
        if (!flag || !*flag) {
            return;
        }
        onStart();
    });
}

Discovery::~Discovery()
{
    if (m_alive) {
        *m_alive = false;
    }
    m_resultCB = nullptr;
    m_locationCB = nullptr;
    cleanup();
    m_delayDiscovery.stop();
}

void Discovery::start(ResultCB &&cb, std::string localHost)
{
    m_resultCB = std::move(cb);
    m_localHost = std::move(localHost);
    m_delayDiscovery.start(0);
}

void Discovery::onStart()
{
    if (!EnsureSocketRuntime()) {
        stop(UpnpCode::CreateSocketFail);
        return;
    }

    m_socket = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (m_socket == INVALID_SOCKET) {
        stop(UpnpCode::CreateSocketFail);
        return;
    }

    sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    if (!m_localHost.empty()) {
        int result = evutil_inet_pton(AF_INET, m_localHost.c_str(), &addr.sin_addr);
        if (result != 1) {
            LOGE("Invalid internal IP: %s", m_localHost.c_str());
            stop(UpnpCode::InvalidInternalIP);
            return;
        }
    }

    if (!m_nic.empty()) {
        auto code = SetBindDevice(m_socket, m_nic.c_str());
        if (code != 0) {
            LOGW("bind device %s failed: %d, fallback to multicast interface", m_nic.c_str(), code);
        }
    }

    int result = ::bind(m_socket, (sockaddr*)&addr, sizeof(addr));
    if (result < 0) {
        LOGE("bind failed: %d", GetSocketError());
        stop(UpnpCode::BindFail);
        return;
    }

    if (SetBroadcast(m_socket, true) < 0) {
        LOGE("SetBroadcast failed: %d", GetSocketError());
        stop(UpnpCode::SetBroadcastFail);
        return;
    }

    if (SetMulticastTTL(m_socket, 2) < 0) {
        LOGE("SetMulticastTTL failed: %d", GetSocketError());
        stop(UpnpCode::SetTTLFail);
        return;
    }

    if (SetMulticastInterface(m_socket, m_localHost) < 0) {
        LOGE("SetMulticastInterface %s failed: %d", m_localHost.c_str(), GetSocketError());
        stop(UpnpCode::BindFail);
        return;
    }

    SetReuseAddr(m_socket, true);

    if (evutil_make_socket_nonblocking(m_socket) != 0) {
        LOGE("make socket non-blocking failed %d.", GetSocketError());
        stop(UpnpCode::NonBlockingFail);
        return;
    }

    std::weak_ptr<bool> alive = m_alive;
    m_readEvent.reset(m_loop->loop(), m_socket, ev::EventPoll::Read, [this, alive] (int32_t, int16_t) {
        auto flag = alive.lock();
        if (!flag || !*flag) {
            return;
        }

        char buffer[4096] = {0};
        sockaddr_in addr;
        socklen_compat_t addrLen = sizeof(addr);
        int32_t len = ::recvfrom(m_socket, buffer, sizeof(buffer) - 1, 0, (sockaddr*)&addr, &addrLen);
        if (len < 0) {
            LOGE("recvfrom failed %d.", GetSocketError());
            if (GetSocketError() != EINTR && GetSocketError() != EAGAIN && GetSocketError() != EWOULDBLOCK) {
                stop(UpnpCode::ReceiveFail);
            }
        } else if (len == 0) {
            stop(UpnpCode::ReceiveFail);
        } else {
            buffer[len] = '\0';
            onResponse(buffer, len);
        }
    });
    result = m_readEvent.start();
    if (result < 0) {
        stop(UpnpCode::EventStartFail);
        return;
    }

    for (int32_t i = 0; kDeviceLists[i]; ++i) {
        request(kDeviceLists[i]);
    }

    startTimeout();
}

void Discovery::onTimeout()
{
    if (m_locationVec.empty()) {
        LOGI("timeout, not found description file location");
        stop(UpnpCode::DescriptionNotFound);
        return;
    }

    LOGI("found %zu description files", m_locationVec.size());
    stop(UpnpCode::OK);
}

void Discovery::stop(UpnpCode code)
{
    cleanup();

    m_code = code;
    ResultCB cb = std::move(m_resultCB);
    if (cb) {
        cb();
    }
}

void Discovery::cleanup()
{
    if (m_socket > 0) {
        m_readEvent.stop();
        CloseSocket(m_socket);
        m_socket = -1;
    }

    stopTimeout();
}

void Discovery::request(const std::string &deviceType)
{
    const char *ssdpRequest =
        "M-SEARCH * HTTP/1.1\r\n"
        "HOST: " SSDP_MCAST_ADDR ":" XSTR(SSDP_PORT) "\r\n"
        "ST: %s\r\n"
        "MAN: \"ssdp:discover\"\r\n"
        "MX: %u\r\n"
        "\r\n";
    char request[1024] = {0};
    snprintf(request, sizeof(request), ssdpRequest, deviceType.c_str(), 2);

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons(SSDP_PORT);
    evutil_inet_pton(AF_INET, SSDP_MCAST_ADDR, &addr.sin_addr);

    int32_t size = ::sendto(m_socket, request, strlen(request), 0, (sockaddr*)&addr, sizeof(addr));
    if (size < 0) {
        LOGE("sendto failed %d.", GetSocketError());
        return;
    }

    LOGI("send 'M-SEARCH' with device type '%s' to " SSDP_MCAST_ADDR ":" XSTR(SSDP_PORT) " succeed", deviceType.c_str());
}

void Discovery::onResponse(const char *buffer, int32_t size)
{
    uint32_t statusCode = 0;
    http::HeaderMap headerMap;
    std::string version;
    if (!http::ParseResponseHead(buffer, size, statusCode, headerMap, &version)) {
        return;
    }

    if (statusCode != HTTP_OK) {
        return;
    }

    auto it = headerMap.find("location");
    if (it == headerMap.end()) {
        LOGE("status: %u. location header not found", statusCode);
        return;
    }

    onLocation(it->second);
}

void Discovery::onLocation(const std::string &location)
{
    constexpr size_t kMaxLocationsPerPath = 128;
    if (m_locationVec.size() >= kMaxLocationsPerPath) return;
    for (const auto &v : m_locationVec) {
        if (v == location) {
            return;
        }
    }

    LOGI("found description file location: (%zu) %s", m_locationVec.size(), location.c_str());
    m_locationVec.push_back(location);
    auto cb = m_locationCB;
    if (cb) {
        cb(location);
    }
}

void Discovery::startTimeout()
{
    LOGD("discovery timeout: %d ms", m_timeoutMs);
    std::weak_ptr<bool> alive = m_alive;
    m_timeout.reset(m_loop->loop(), [this, alive] () {
        auto flag = alive.lock();
        if (!flag || !*flag) {
            return;
        }
        onTimeout();
    });
    m_timeout.start(m_timeoutMs);
}

void Discovery::stopTimeout()
{
    m_timeout.stop();
}

} // namespace upnp
} // namespace eular
