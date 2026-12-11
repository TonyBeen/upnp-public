/*************************************************************************
    > File Name: http_client.h
    > Author: hsz
    > Brief: Async HTTP client using libevent
    > Created Time: 2025年09月11日 星期四 11时19分22秒
 ************************************************************************/

#ifndef __UPNP_HTTP_CLIENT_H__
#define __UPNP_HTTP_CLIENT_H__

#include <event2/event.h>
#include <event2/buffer.h>
#include <event2/bufferevent.h>
#include <event2/http.h>
#include <string>
#include <functional>
#include <memory>

#include "http_util.h"

namespace http {

using ResponseCallback = std::function<void(int code, const std::string& response)>;
using ErrorCallback = std::function<void(const std::string& error)>;

class AsyncClient
{
public:
    AsyncClient(struct event_base* base = nullptr);
    ~AsyncClient();

    bool get(const std::string& url, ResponseCallback on_response, ErrorCallback on_error = nullptr);
    bool post(const std::string& url, const std::string& data, 
              ResponseCallback on_response, ErrorCallback on_error = nullptr);

    void setConnectTimeout(int timeout_ms);
    void setReadTimeout(int timeout_ms);
    void setNic(const std::string &nic) { m_interface = nic; }
    void setLocalAddress(const std::string &address) { m_localAddress = address; }

    void appendHeader(const std::string& key, const std::string& value);
    void clearHeaders();
    void cancel();

private:
    struct event_base* m_base;
    struct evhttp_connection* m_conn;
    bool m_own_base;
    int m_connect_timeout;
    int m_read_timeout;
    std::string m_interface;
    std::string m_localAddress;

    HeaderMap m_headers;
    std::shared_ptr<bool> m_alive;

    // 创建绑定到指定 IP 的 bufferevent
    struct bufferevent* createBoundBufferevent();
    bool makeRequest(enum evhttp_cmd_type method, const std::string& url, 
                    const std::string& data, ResponseCallback on_response, ErrorCallback on_error);
    struct RequestContext;
    RequestContext* m_currentContext{nullptr};
    static void httpRequestDone(struct evhttp_request* req, void* arg);
};

} // namespace http

#endif // __UPNP_HTTP_CLIENT_H__
