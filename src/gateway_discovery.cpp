#include "upnp/gateway_discovery.h"

#include <algorithm>

#include "socket_utils.h"
#include "description.h"
#include "discovery.h"

namespace eular {
namespace upnp {

GatewayDiscovery::GatewayDiscovery(ev::EventLoop *loop) :
    m_loop(loop),
    m_alive(std::make_shared<bool>(true))
{
}

GatewayDiscovery::~GatewayDiscovery()
{
    *m_alive = false;
    m_resultCB = nullptr;
    cancelPending();
}

void GatewayDiscovery::cancelPending()
{
    if (m_operation) *m_operation = false;
    m_deadline.stop();
    m_discoveries.clear();
    m_descriptions.clear();
    m_pendingDescriptions.clear();
    m_activeDescriptions = 0;
    m_discoveriesRemaining = 0;
    m_descriptionCount = 0;
    m_pumpingDescriptions = false;
}

void GatewayDiscovery::discover(const std::vector<std::string> &localIps, ResultCB &&cb)
{
    cancelPending();
    m_operation = std::make_shared<bool>(true);
    m_resultCB = std::move(cb);
    m_paths.clear();
    m_gateways.clear();
    m_lastError = UpnpCode::DescriptionNotFound;

    for (const auto &localIp : localIps) {
        if (std::any_of(m_paths.begin(), m_paths.end(), [&localIp](const GatewayPath &path) {
                return path.localIp == localIp;
            })) continue;
        GatewayPath path;
        path.localIp = localIp;
        GetInterfaceNameForAddress(localIp, path.interfaceName);
        m_paths.emplace_back(std::move(path));
    }
    if (m_paths.empty()) {
        finish(m_lastError);
        return;
    }

    std::weak_ptr<bool> alive = m_alive;
    std::weak_ptr<bool> operation = m_operation;
    if (!m_deadline.reset(m_loop->loop(), [this, alive, operation] {
            auto flag = alive.lock();
            auto current = operation.lock();
            if (flag && *flag && current && *current) {
                finish(m_gateways.empty() ? m_lastError : UpnpCode::OK);
            }
        }) || !m_deadline.start(m_timeoutMs)) {
        finish(UpnpCode::EventStartFail);
        return;
    }

    m_discoveriesRemaining = m_paths.size();
    // Keep one third of the overall budget for pending description requests.
    const uint32_t discoveryTimeoutMs = m_timeoutMs - m_timeoutMs / 3;
    for (size_t i = 0; i < m_paths.size(); ++i) {
        auto discovery = std::make_shared<Discovery>(m_loop);
        discovery->setTimeout(discoveryTimeoutMs);
        discovery->setNic(m_paths[i].interfaceName);
        discovery->setLocationCallback([this, alive, operation, i] (const std::string &location) {
            auto flag = alive.lock();
            auto current = operation.lock();
            if (flag && *flag && current && *current) enqueueDescription(i, location);
        });
        std::weak_ptr<Discovery> weakDiscovery = discovery;
        m_discoveries.push_back(discovery);
        discovery->start([this, alive, operation, weakDiscovery] {
            auto flag = alive.lock();
            auto current = operation.lock();
            auto item = weakDiscovery.lock();
            if (!flag || !*flag || !current || !*current || !item) return;
            if (item->code() != UpnpCode::OK) m_lastError = item->code();
            --m_discoveriesRemaining;
            maybeFinish();
        }, m_paths[i].localIp);
    }
}

void GatewayDiscovery::discoverByInterfaces(const std::vector<std::string> &interfaceNames, ResultCB &&cb)
{
    std::vector<std::string> localIps;
    for (const auto &interfaceName : interfaceNames) {
        std::vector<std::string> addresses;
        if (GetLocalAddressesForInterface(interfaceName, addresses)) {
            localIps.insert(localIps.end(), addresses.begin(), addresses.end());
        }
    }
    discover(localIps, std::move(cb));
}

void GatewayDiscovery::discoverByUrl(const std::string &url, const std::string &localIp, ResultCB &&cb)
{
    cancelPending();
    m_operation = std::make_shared<bool>(true);
    m_resultCB = std::move(cb);
    m_paths.clear();
    m_gateways.clear();
    m_lastError = UpnpCode::DescriptionNotFound;

    std::string ip = localIp;
    std::string interfaceName;
    if (ip.empty()) {
        std::string host;
        uint16_t port = 80;
        if (ParseHttpHostPort(url, host, port)) GetLocalAddressForRemote(host, port, ip);
    }
    if (!ip.empty()) GetInterfaceNameForAddress(ip, interfaceName);
    m_paths.push_back({ip, interfaceName});

    std::weak_ptr<bool> alive = m_alive;
    std::weak_ptr<bool> operation = m_operation;
    if (!m_deadline.reset(m_loop->loop(), [this, alive, operation] {
            auto flag = alive.lock();
            auto current = operation.lock();
            if (flag && *flag && current && *current) finish(m_gateways.empty() ? m_lastError : UpnpCode::OK);
        }) || !m_deadline.start(m_timeoutMs)) {
        finish(UpnpCode::EventStartFail);
        return;
    }
    enqueueDescription(0, url);
}

void GatewayDiscovery::enqueueDescription(size_t pathIndex, const std::string &location)
{
    constexpr size_t kMaxDescriptions = 128;
    if (m_descriptionCount >= kMaxDescriptions) return;
    ++m_descriptionCount;
    m_pendingDescriptions.emplace_back(pathIndex, location);
    pumpDescriptions();
}

void GatewayDiscovery::pumpDescriptions()
{
    constexpr size_t kMaxConcurrentDescriptions = 32;
    if (m_pumpingDescriptions) return;
    m_pumpingDescriptions = true;
    std::weak_ptr<bool> alive = m_alive;
    std::weak_ptr<bool> operation = m_operation;
    while (m_activeDescriptions < kMaxConcurrentDescriptions && !m_pendingDescriptions.empty()) {
        auto task = std::move(m_pendingDescriptions.front());
        m_pendingDescriptions.pop_front();
        ++m_activeDescriptions;
        startDescription(task.first, task.second);
        auto flag = alive.lock();
        auto current = operation.lock();
        if (!flag || !*flag || !current || !*current) return;
    }
    m_pumpingDescriptions = false;
    maybeFinish();
}

void GatewayDiscovery::maybeFinish()
{
    if (!m_pumpingDescriptions && m_discoveriesRemaining == 0 && m_activeDescriptions == 0 &&
        m_pendingDescriptions.empty()) {
        finish(m_gateways.empty() ? m_lastError : UpnpCode::OK);
    }
}

void GatewayDiscovery::startDescription(size_t pathIndex, const std::string &location)
{
    auto description = std::make_shared<Description>(m_loop);
    description->setNic(m_paths[pathIndex].interfaceName);
    description->setLocalAddress(m_paths[pathIndex].localIp);
    std::weak_ptr<bool> alive = m_alive;
    std::weak_ptr<bool> operation = m_operation;
    std::weak_ptr<Description> weakDescription = description;
    m_descriptions.push_back(description);
    description->start(location, [this, alive, operation, weakDescription, pathIndex, location] {
        auto flag = alive.lock();
        auto current = operation.lock();
        auto item = weakDescription.lock();
        if (!flag || !*flag || !current || !*current || !item) return;
        if (item->code() == UpnpCode::OK && !item->getServices().empty()) {
            addGateway(pathIndex, location, *item);
        } else if (item->code() != UpnpCode::OK) {
            m_lastError = item->code();
        }
        m_descriptions.erase(std::remove(m_descriptions.begin(), m_descriptions.end(), item), m_descriptions.end());
        --m_activeDescriptions;
        pumpDescriptions();
    });
}

void GatewayDiscovery::addGateway(size_t pathIndex, const std::string &location, const Description &description)
{
    const std::string &udn = description.getUDN();
    if (!udn.empty()) {
        for (auto &gateway : m_gateways) {
            if (gateway.udn == udn) {
                const auto &path = m_paths[pathIndex];
                const auto existingPath = std::find_if(gateway.paths.begin(), gateway.paths.end(),
                    [&path](const GatewayPath &item) {
                        return item.localIp == path.localIp && item.interfaceName == path.interfaceName;
                    });
                if (existingPath == gateway.paths.end()) gateway.paths.push_back(path);
                if (gateway.cif.controlUrl.empty() && !description.getCifService().control_url.empty()) {
                    gateway.cif = {description.getCifService().control_url, description.getCifService().service_type};
                }
                for (const auto &service : description.getServices()) {
                    auto found = std::find_if(gateway.services.begin(), gateway.services.end(), [&service] (const GatewayService &item) {
                        return item.controlUrl == service.control_url && item.serviceType == service.service_type;
                    });
                    if (found == gateway.services.end()) {
                        gateway.services.push_back({service.control_url, service.service_type});
                    }
                }
                return;
            }
        }
    }

    GatewayInfo gateway;
    gateway.location = location;
    gateway.udn = udn;
    if (!description.getCifService().control_url.empty()) {
        gateway.cif = {description.getCifService().control_url, description.getCifService().service_type};
    }
    for (const auto &service : description.getServices()) {
        gateway.services.push_back({service.control_url, service.service_type});
    }
    gateway.paths.push_back(m_paths[pathIndex]);
    m_gateways.emplace_back(std::move(gateway));
}

void GatewayDiscovery::finish(UpnpCode code)
{
    if (code == UpnpCode::OK || !m_gateways.empty()) {
        const auto pathOrder = [this](const GatewayPath &path) {
            auto it = std::find_if(m_paths.begin(), m_paths.end(), [&path](const GatewayPath &candidate) {
                return candidate.localIp == path.localIp && candidate.interfaceName == path.interfaceName;
            });
            return std::distance(m_paths.begin(), it);
        };
        std::stable_sort(m_gateways.begin(), m_gateways.end(), [&pathOrder](const GatewayInfo &a, const GatewayInfo &b) {
            auto firstOrder = [&pathOrder](const GatewayInfo &gateway) {
                auto it = std::min_element(gateway.paths.begin(), gateway.paths.end(),
                    [&pathOrder](const GatewayPath &x, const GatewayPath &y) { return pathOrder(x) < pathOrder(y); });
                return pathOrder(*it);
            };
            return firstOrder(a) < firstOrder(b);
        });
        for (auto &gateway : m_gateways) {
            if (gateway.paths.size() <= 1) {
                continue;
            }
            std::stable_sort(gateway.paths.begin(), gateway.paths.end(), [&pathOrder](const GatewayPath &a, const GatewayPath &b) {
                return pathOrder(a) < pathOrder(b);
            });

            std::string targetUrl = gateway.location;
            if (targetUrl.empty() && !gateway.services.empty()) {
                targetUrl = gateway.services.front().controlUrl;
            }

            std::string remoteHost;
            uint16_t remotePort = 80;
            if (ParseHttpHostPort(targetUrl, remoteHost, remotePort)) {
                std::string preferredLocalIp;
                if (GetLocalAddressForRemote(remoteHost, remotePort, preferredLocalIp)) {
                    auto it = std::find_if(gateway.paths.begin(), gateway.paths.end(),
                                           [&preferredLocalIp](const GatewayPath &p) {
                                               return p.localIp == preferredLocalIp;
                                           });
                    if (it != gateway.paths.end() && it != gateway.paths.begin()) {
                        GatewayPath preferredPath = *it;
                        gateway.paths.erase(it);
                        gateway.paths.insert(gateway.paths.begin(), std::move(preferredPath));
                    }
                }
            }
        }
    }

    cancelPending();
    m_code = code;
    ResultCB cb = std::move(m_resultCB);
    if (cb) {
        cb(code);
    }
}

} // namespace upnp
} // namespace eular
