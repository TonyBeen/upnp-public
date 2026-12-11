/*************************************************************************
    > File Name: unmapper.h
    > Author: hsz
    > Brief:
    > Created Time: 2025年09月24日 星期三 16时58分08秒
 ************************************************************************/

#ifndef __UPNP_UNMAPPER_H__
#define __UPNP_UNMAPPER_H__

#include <stdint.h>
#include <string>
#include <vector>
#include <map>
#include <memory>
#include <functional>

#include <event/loop.h>
#include <upnp/base.h>

namespace http {
class AsyncClient;
} // namespace http

namespace eular {
namespace upnp {
class UnMapper {
    UnMapper(const UnMapper &) = delete;
    UnMapper &operator=(const UnMapper &) = delete;
public:
    using FinishCallback = std::function<void(UnMapper *, int32_t)>;

    UnMapper(ev::EventLoop *loop, FinishCallback &&cb);
    ~UnMapper();

    void setControlUrl(const std::string &controlUrl) { m_controlUrl = controlUrl; }
    void setServiceType(const std::string &serviceType) { m_serviceType = serviceType; }
    void setNicName(const std::string &name);
    void setLocalAddress(const std::string &address);

    void cleanMappedPorts(const std::vector<UnMapInfo> &tasks);
    void cleanMappedPorts(const std::vector<MappingStatus> &mappings);
    void deletePorts(const std::vector<UnMapInfo> &tasks);
    const std::vector<UnMapInfo> &getTasksStatus();
    const std::map<uint32_t, MappedPortEntry> &getMappedPorts();
    bool  hasMappedPorts(Protocol proto, uint16_t externalPort) const;

protected:
    void stop(int32_t status);
    void doGetGenericPortMappingEntry();
    void onGetGenericPortMappingEntrySuccess(const std::string &response);
    void onGetGenericPortMappingEntryError();

    void doDeletePortMapping();
    void doDeletePortMappingDirect();
    void onDeletePortMappingSuccess();
    void onDeletePortMappingError(int32_t code);

    bool checkSame(const UnMapInfo &task, const MappedPortEntry &entry);

private:
    ev::EventLoop*  m_loop;
    FinishCallback  m_finishCallback{};
    std::shared_ptr<bool> m_alive;

    std::string     m_controlUrl;
    std::string     m_serviceType;
    size_t          m_taskIndex{0};
    size_t          m_mappedIndex{0};

    std::vector<UnMapInfo>              m_tasks{};
    std::map<uint16_t, MappedPortEntry> m_mappedPortsUdp{};
    std::map<uint16_t, MappedPortEntry> m_mappedPortsTcp{};
    std::map<uint32_t, MappedPortEntry> m_mappedPorts{};
    std::shared_ptr<http::AsyncClient>  m_httpClient{};
};

} // namespace upnp
} // namespace eular

#endif // __UPNP_UNMAPPER_H__
