/*************************************************************************
    > File Name: upnp_mapper.h
    > Author: hsz
    > Brief:
    > Created Time: 2025年09月10日 星期三 14时43分23秒
 ************************************************************************/

#ifndef __UPNP_MAPPER_H__
#define __UPNP_MAPPER_H__

#include <stdint.h>
#include <string>
#include <vector>
#include <memory>
#include <functional>

#include <event/loop.h>
#include <upnp/base.h>

namespace http {
class AsyncClient;
} // namespace http

namespace eular {
namespace upnp {
class UnMapper;

class Mapper
{
    Mapper(const Mapper &) = delete;
    Mapper &operator=(const Mapper &) = delete;
public:
    using Ptr = std::unique_ptr<Mapper>;
    using SP  = std::shared_ptr<Mapper>;
    using WP  = std::weak_ptr<Mapper>;

    using MapResultCB = std::function<void(int32_t)>;
    Mapper(ev::EventLoop *loop, const GatewayInfo &gateway);
    ~Mapper();

    void mapPorts(const std::vector<MappedInfo> &tasks, MapResultCB &&cb = nullptr);
    const std::vector<MappingStatus> &getMappedPorts() const;
    const std::string &getExternalIP() const { return m_externalIp; }

protected:
    void stop(UpnpCode code);

    void startGatewayAttempt();
    bool tryNextGatewayAttempt(UpnpCode code);

    void doGetExternalIP();
    void onGetExternalIPSuccess(const std::string &httpResponse);
    void onGetExternalIPFailed();

    void doMapping();
    void onMapFinished(UpnpCode code);

    void doGetSpecificPortMappingEntry();
    void onGetSpecificPortMappingEntrySuccess(const std::string &httpResponse);
    void onGetSpecificPortMappingEntryFailed();

    void doAddPortMapping();
    void onAddPortMappingSuccess();
    void onAddPortMappingFailed();

    void doDeletePortMapping();
    void onDeletePortMappingSuccess();
    void onDeletePortMappingFailed();

    const std::string &controlUrl() const;
    const std::string &serviceType() const;

private:
    ev::EventLoop*          m_loop{};
    std::string             m_externalIp;
    std::string             m_localHost;
    GatewayInfo             m_gateway;
    size_t                  m_pathIndex{0};
    size_t                  m_serviceIndex{0};
    size_t                  m_taskIndex{0};
    std::vector<MappedInfo> m_mapTasks;
    MapResultCB             m_mapResultCB;
    UpnpCode                m_code{UpnpCode::OK};
    std::shared_ptr<bool>   m_alive;

    std::vector<MappingStatus>          m_mappedPorts;
    std::shared_ptr<http::AsyncClient>  m_httpClient{};
};

} // namespace upnp
} // namespace eular

#endif // __UPNP_MAPPER_H__
