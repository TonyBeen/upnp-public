#ifndef UPNPEV_INTERNAL_DESCRIPTION_H
#define UPNPEV_INTERNAL_DESCRIPTION_H

#include <functional>
#include <list>
#include <memory>
#include <string>

#include <event/loop.h>
#include <upnp/code.h>

namespace http {
class AsyncClient;
}

namespace eular {
namespace upnp {

class Description {
    Description(const Description &) = delete;
    Description &operator=(const Description &) = delete;
public:
    using ResultCB = std::function<void()>;
    struct Service {
        std::string control_url;
        std::string service_type;
    };

    explicit Description(ev::EventLoop *loop);
    ~Description();

    void start(const std::string &location, ResultCB &&cb);
    void setNic(const std::string &nic);
    void setLocalAddress(const std::string &address);
    const std::string &getControlURL() const { return m_currentService.control_url; }
    const std::string &getServiceType() const { return m_currentService.service_type; }
    const std::string &getUDN() const { return m_udn; }
    const std::list<Service> &getServices() const { return m_services; }
    const Service &getCifService() const { return m_cifService; }
    UpnpCode code() const { return m_code; }
    bool nextService();

private:
    void stop(UpnpCode code);
    UpnpCode parseServices(const std::string &responseBody);

    ev::EventLoop *m_loop{};
    http::AsyncClient *m_client{};
    std::string m_location;
    std::string m_udn;
    ResultCB m_resultCB{};
    UpnpCode m_code{UpnpCode::OK};
    std::shared_ptr<bool> m_alive;
    std::list<Service> m_services;
    Service m_currentService;
    Service m_cifService;
};

} // namespace upnp
} // namespace eular

#endif
