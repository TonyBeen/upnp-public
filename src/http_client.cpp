/*************************************************************************
    > File Name: http_client.cpp
    > Author: hsz
    > Brief: Async HTTP client implementation using libevent
    > Created Time: 2025年09月11日 星期四 11时19分25秒
 ************************************************************************/

#include "http_client.h"
#include <event2/event.h>
#include <event2/http.h>
#include <event2/buffer.h>
#include <event2/util.h>

#if defined(_WIN32)
#include <string.h>
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <strings.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <unistd.h>
#endif

#include <iostream>
#include <memory>
#include <cstring>

#include "socket_utils.h"

namespace http {
static int CaseInsensitiveCompare(const char *left, const char *right)
{
#if defined(_WIN32)
    return _stricmp(left, right);
#else
    return strcasecmp(left, right);
#endif
}

struct AsyncClient::RequestContext {
    ResponseCallback on_response;
    ErrorCallback on_error;
    std::weak_ptr<bool> alive;
    AsyncClient* client{nullptr};
    std::string error_message{"Request failed: no response"};
};

AsyncClient::AsyncClient(struct event_base* base) 
    : m_base(base), m_conn(nullptr), m_own_base(false), 
      m_connect_timeout(3000), m_read_timeout(5000),
      m_alive(std::make_shared<bool>(true))
{
    if (!m_base) {
        m_base = event_base_new();
        m_own_base = true;
    }
}

AsyncClient::~AsyncClient()
{
    if (m_alive) {
        *m_alive = false;
    }

    if (m_conn) {
        evhttp_connection_free(m_conn);
        m_conn = nullptr;
    }

    if (m_currentContext) {
        m_currentContext->client = nullptr;
        delete m_currentContext;
        m_currentContext = nullptr;
    }

    if (m_own_base && m_base) {
        event_base_free(m_base);
    }
}

bool AsyncClient::get(const std::string& url, ResponseCallback on_response, ErrorCallback on_error)
{
    return makeRequest(EVHTTP_REQ_GET, url, "", on_response, on_error);
}

bool AsyncClient::post(const std::string& url, const std::string& data, 
                      ResponseCallback on_response, ErrorCallback on_error)
{
    return makeRequest(EVHTTP_REQ_POST, url, data, on_response, on_error);
}

void AsyncClient::setConnectTimeout(int timeout_ms)
{
    m_connect_timeout = timeout_ms;
}

void AsyncClient::setReadTimeout(int timeout_ms)
{
    m_read_timeout = timeout_ms;
}

void AsyncClient::appendHeader(const std::string &key, const std::string &value)
{
    m_headers[key] = value;
}

void AsyncClient::clearHeaders()
{
    m_headers.clear();
}

void AsyncClient::cancel()
{
    if (m_alive) {
        *m_alive = false;
    }

    if (m_conn) {
        evhttp_connection_free(m_conn);
        m_conn = nullptr;
    }

    if (m_currentContext) {
        m_currentContext->client = nullptr;
        delete m_currentContext;
        m_currentContext = nullptr;
    }

    m_alive = std::make_shared<bool>(true);
}

bufferevent *AsyncClient::createBoundBufferevent()
{
    if (!eular::upnp::EnsureSocketRuntime()) {
        return nullptr;
    }

    // 创建 socket
    socket_t fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd == INVALID_SOCKET) {
        return nullptr;
    }

    if (!m_interface.empty()) {
        if (eular::upnp::SetBindDevice(fd, m_interface.c_str()) != 0) {
            eular::upnp::CloseSocket(fd);
            return nullptr;
        }
    }

    // 绑定到指定本地 IP
    struct sockaddr_in local_addr;
    memset(&local_addr, 0, sizeof(local_addr));
    local_addr.sin_family = AF_INET;
    local_addr.sin_addr.s_addr = INADDR_ANY;
    local_addr.sin_port = 0;  // 让系统自动分配端口

    if (!m_localAddress.empty() &&
        evutil_inet_pton(AF_INET, m_localAddress.c_str(), &local_addr.sin_addr) != 1) {
        eular::upnp::CloseSocket(fd);
        return nullptr;
    }

    if (bind(fd, (struct sockaddr*)&local_addr, sizeof(local_addr)) < 0) {
        eular::upnp::CloseSocket(fd);
        return nullptr;
    }

    // 设置非阻塞
    evutil_make_socket_nonblocking(fd);

    // 创建 bufferevent
    struct bufferevent* bev = bufferevent_socket_new(
        m_base, 
        fd, 
        BEV_OPT_CLOSE_ON_FREE
    );

    if (!bev) {
        eular::upnp::CloseSocket(fd);
        return nullptr;
    }

    return bev;
}

bool AsyncClient::makeRequest(enum evhttp_cmd_type method, const std::string &url,
                              const std::string &data, ResponseCallback on_response, ErrorCallback on_error)
{
    // Parse URL
    struct evhttp_uri* http_uri = evhttp_uri_parse(url.c_str());
    if (!http_uri) {
        if (on_error) on_error("Invalid URL: " + url);
        return false;
    }

    const char* host = evhttp_uri_get_host(http_uri);
    if (host == nullptr || host[0] == '\0') {
        evhttp_uri_free(http_uri);
        if (on_error) on_error("Invalid URL host: " + url);
        return false;
    }

    const char* scheme = evhttp_uri_get_scheme(http_uri);
    if (scheme != nullptr && CaseInsensitiveCompare(scheme, "http") != 0) {
        evhttp_uri_free(http_uri);
        if (on_error) on_error("Unsupported URL scheme: " + std::string(scheme));
        return false;
    }

    int port = evhttp_uri_get_port(http_uri);
    if (port == -1) {
        port = 80;
    }

    const char* path = evhttp_uri_get_path(http_uri);
    const char* query = evhttp_uri_get_query(http_uri);

    std::string full_path = path ? path : "/";
    if (query) {
        full_path += "?";
        full_path += query;
    }

    // Create connection
    if (m_conn) {
        evhttp_connection_free(m_conn);
        m_conn = nullptr;
    }
    if (m_currentContext) {
        m_currentContext->client = nullptr;
        delete m_currentContext;
        m_currentContext = nullptr;
    }

    struct bufferevent* bev = createBoundBufferevent();
    if (!bev) {
        evhttp_uri_free(http_uri);
        if (on_error) on_error("Failed to create bufferevent");
        return false;
    }

    m_conn = evhttp_connection_base_bufferevent_new(m_base, nullptr, bev, host, port);
    if (!m_conn) {
        bufferevent_free(bev);
        evhttp_uri_free(http_uri);
        if (on_error) on_error("Failed to create connection");
        return false;
    }

    // Set timeouts
    evhttp_connection_set_timeout(m_conn, m_read_timeout / 1000);
    evhttp_connection_set_retries(m_conn, 1);

    m_currentContext = new RequestContext{on_response, on_error, m_alive, this, "Request failed: no response"};
    // Create request
    struct evhttp_request* req = evhttp_request_new(httpRequestDone, m_currentContext);
    if (!req) {
        evhttp_uri_free(http_uri);
        if (on_error) on_error("Failed to create request");
        delete m_currentContext;
        m_currentContext = nullptr;
        return false;
    }

    evhttp_request_set_header_cb(req, nullptr);
    evhttp_request_set_error_cb(req, [](enum evhttp_request_error error, void* arg) {
        auto* ctx = static_cast<RequestContext*>(arg);
        if (ctx) {
            ctx->error_message = "HTTP request error: " + std::to_string(error);
        }
    });

    // Set headers
    struct evkeyvalq* headers = evhttp_request_get_output_headers(req);
    evhttp_add_header(headers, "Host", host);
    // evhttp_add_header(headers, "Connection", "close");

    if (method == EVHTTP_REQ_POST) {
        evhttp_add_header(headers, "Content-Length", std::to_string(data.size()).c_str());

        struct evbuffer* output_buffer = evhttp_request_get_output_buffer(req);
        evbuffer_add(output_buffer, data.data(), data.size());
    }

    // Set custom headers
    for (const auto& header : m_headers) {
        evhttp_add_header(headers, header.first.c_str(), header.second.c_str());
    }
    m_headers.clear();

    // Make request
    int ret = evhttp_make_request(m_conn, req, method, full_path.c_str());
    evhttp_uri_free(http_uri);
    if (ret != 0) {
        if (on_error) on_error("Failed to make HTTP request");
        evhttp_request_free(req);
        delete m_currentContext;
        m_currentContext = nullptr;
        return false;
    }

    return true;
}

void AsyncClient::httpRequestDone(struct evhttp_request* req, void* arg)
{
    auto* ctx = static_cast<RequestContext*>(arg);
    if (!ctx) {
        return;
    }

    if (ctx->client) {
        ctx->client->m_currentContext = nullptr;
    }

    auto alive = ctx->alive.lock();
    if (!alive || !*alive) {
        delete ctx;
        return;
    }

    if (!req) {
        ErrorCallback on_error = std::move(ctx->on_error);
        std::string error_message = std::move(ctx->error_message);
        delete ctx;
        if (on_error) {
            on_error(error_message);
        }
        return;
    }

    int code = evhttp_request_get_response_code(req);

    struct evbuffer* buf = evhttp_request_get_input_buffer(req);
    size_t len = evbuffer_get_length(buf);
    std::string response;
    response.resize(len);
    if (len > 0) {
        evbuffer_remove(buf, &response[0], len);
    }

    ResponseCallback on_response = std::move(ctx->on_response);
    delete ctx;
    if (on_response) {
        on_response(code, response);
    }
}

} // namespace http
