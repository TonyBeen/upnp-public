#ifndef __UPNP_GATEWAY_DISCOVERY_H__
#define __UPNP_GATEWAY_DISCOVERY_H__

#include <functional>
#include <deque>
#include <memory>
#include <string>
#include <vector>

#include <event/loop.h>
#include <event/timer.h>
#include <upnp/base.h>
#include <upnp/code.h>

namespace eular {
namespace upnp {
class Discovery;
class Description;

// Discovers and validates IGDs separately for every supplied local IPv4.
class GatewayDiscovery {
    GatewayDiscovery(const GatewayDiscovery &) = delete;
    GatewayDiscovery &operator=(const GatewayDiscovery &) = delete;
public:
    using ResultCB = std::function<void(int32_t)>;

    explicit GatewayDiscovery(ev::EventLoop *loop);
    ~GatewayDiscovery();

    void discover(const std::vector<std::string> &localIps = {}, ResultCB &&cb = nullptr);
    void discoverByInterfaces(const std::vector<std::string> &interfaceNames, ResultCB &&cb = nullptr);
    void discoverByUrl(const std::string &url, const std::string &localIp = "", ResultCB &&cb = nullptr);
    // Overall discovery deadline in milliseconds, including description requests.
    void setDiscoverTimeout(uint32_t timeout) { m_timeoutMs = timeout; }

    UpnpCode code() const { return m_code; }
    const std::vector<GatewayInfo> &gateways() const { return m_gateways; }

private:
    void cancelPending();
    void enqueueDescription(size_t pathIndex, const std::string &location);
    void pumpDescriptions();
    void maybeFinish();
    void startDescription(size_t pathIndex, const std::string &location);
    void addGateway(size_t pathIndex, const std::string &location, const Description &description);
    void finish(UpnpCode code);

    ev::EventLoop *m_loop{};
    uint32_t m_timeoutMs{3000};
    std::vector<GatewayPath> m_paths;
    UpnpCode m_lastError{UpnpCode::DescriptionNotFound};
    UpnpCode m_code{UpnpCode::OK};
    ResultCB m_resultCB;
    std::vector<GatewayInfo> m_gateways;
    std::vector<std::shared_ptr<Discovery>> m_discoveries;
    std::vector<std::shared_ptr<Description>> m_descriptions;
    std::deque<std::pair<size_t, std::string>> m_pendingDescriptions;
    size_t m_activeDescriptions{0};
    size_t m_discoveriesRemaining{0};
    size_t m_descriptionCount{0};
    bool m_pumpingDescriptions{false};
    ev::EventTimer m_deadline;
    std::shared_ptr<bool> m_operation;
    std::shared_ptr<bool> m_alive;
};
} // namespace upnp
} // namespace eular

#endif
