#ifndef UPNPEV_INTERNAL_DISCOVERY_H
#define UPNPEV_INTERNAL_DISCOVERY_H

#include <functional>
#include <memory>
#include <string>
#include <vector>

#include <event/loop.h>
#include <event/poll.h>
#include <event/timer.h>
#include <upnp/code.h>

namespace eular {
namespace upnp {

class Discovery {
    Discovery(const Discovery &) = delete;
    Discovery &operator=(const Discovery &) = delete;
public:
    using ResultCB = std::function<void()>;

    explicit Discovery(ev::EventLoop *loop);
    ~Discovery();

    void start(ResultCB &&cb, std::string localHost = "");
    UpnpCode code() const { return m_code; }
    const std::vector<std::string> &locations() const { return m_locationVec; }
    void setNic(const std::string &nic) { m_nic = nic; }
    void setTimeout(uint32_t timeout) { m_timeoutMs = timeout; }
    void setLocationCallback(std::function<void(const std::string &)> cb) { m_locationCB = std::move(cb); }

private:
    void onStart();
    void onTimeout();
    void stop(UpnpCode code);
    void cleanup();
    void request(const std::string &deviceType);
    void onResponse(const char *buffer, int32_t size);
    void onLocation(const std::string &location);
    void startTimeout();
    void stopTimeout();

    ev::EventLoop *m_loop{};
    socket_t m_socket{static_cast<socket_t>(-1)};
    uint32_t m_timeoutMs{3000};
    ev::EventTimer m_timeout;
    ev::EventTimer m_delayDiscovery;
    ev::EventPoll m_readEvent;
    std::string m_nic;
    std::string m_localHost;
    UpnpCode m_code{UpnpCode::OK};
    ResultCB m_resultCB;
    std::function<void(const std::string &)> m_locationCB;
    std::shared_ptr<bool> m_alive;
    std::vector<std::string> m_locationVec;
};

} // namespace upnp
} // namespace eular

#endif
