#ifndef UPNPEV_TEST_MOCK_UPNP_SERVER_H
#define UPNPEV_TEST_MOCK_UPNP_SERVER_H

#if defined(_WIN32)
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <map>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>

#if defined(_WIN32)
using MockSocket = SOCKET;
using MockSockLen = int;
static constexpr MockSocket kInvalidMockSocket = INVALID_SOCKET;
#else
using MockSocket = int;
using MockSockLen = socklen_t;
static constexpr MockSocket kInvalidMockSocket = -1;
#endif

static void CloseMockSocket(MockSocket fd)
{
#if defined(_WIN32)
    closesocket(fd);
#else
    close(fd);
#endif
}

static void ShutdownMockSocket(MockSocket fd)
{
#if defined(_WIN32)
    shutdown(fd, SD_BOTH);
#else
    shutdown(fd, SHUT_RDWR);
#endif
}

class MockUpnpServer {
public:
    static constexpr int32_t kUpnpSpecifiedArrayIndexInvalid = 713;
    static constexpr int32_t kUpnpNoSuchEntryInArray = 714;

    struct Mapping {
        std::string proto;
        uint16_t externalPort;
        uint16_t internalPort;
        uint64_t duration;
        std::string internalIp;
        std::string description;
    };

    MockUpnpServer() = default;
    ~MockUpnpServer() { stop(); }

    bool start()
    {
#if defined(_WIN32)
        WSADATA wsaData;
        if (WSAStartup(MAKEWORD(2, 2), &wsaData) != 0) {
            return false;
        }
#endif
        m_fd = ::socket(AF_INET, SOCK_STREAM, 0);
        if (m_fd == kInvalidMockSocket) {
            return false;
        }

        int reuse = 1;
        ::setsockopt(m_fd, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char *>(&reuse), sizeof(reuse));

        sockaddr_in addr {};
        addr.sin_family = AF_INET;
        addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        addr.sin_port = 0;
        if (::bind(m_fd, reinterpret_cast<sockaddr *>(&addr), sizeof(addr)) != 0) {
            stop();
            return false;
        }

        MockSockLen len = sizeof(addr);
        if (::getsockname(m_fd, reinterpret_cast<sockaddr *>(&addr), &len) != 0) {
            stop();
            return false;
        }
        m_port = ntohs(addr.sin_port);

        if (::listen(m_fd, 16) != 0) {
            stop();
            return false;
        }

        m_running = true;
        m_thread = std::thread([this] { serve(); });
        return true;
    }

    void stop()
    {
        m_running = false;
        if (m_fd != kInvalidMockSocket) {
            ShutdownMockSocket(m_fd);
            CloseMockSocket(m_fd);
            m_fd = kInvalidMockSocket;
        }
        if (m_thread.joinable()) {
            m_thread.join();
        }
    }

    std::string rootUrl() const
    {
        return "http://127.0.0.1:" + std::to_string(m_port) + "/root.xml";
    }

    uint16_t port() const
    {
        return m_port;
    }

    std::string controlUrl() const
    {
        return "http://127.0.0.1:" + std::to_string(m_port) + "/control";
    }

    void addMapping(const Mapping &mapping)
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_mappings[mappingKey(mapping.proto, mapping.externalPort)] = mapping;
    }

    bool hasMapping(const std::string &proto, uint16_t externalPort) const
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        return m_mappings.find(mappingKey(proto, externalPort)) != m_mappings.end();
    }

    void removeMapping(const std::string &proto, uint16_t externalPort)
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_mappings.erase(mappingKey(proto, externalPort));
    }

    uint64_t mappingDuration(const std::string &proto, uint16_t externalPort) const
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        auto it = m_mappings.find(mappingKey(proto, externalPort));
        return it == m_mappings.end() ? 0 : it->second.duration;
    }

private:
    void serve()
    {
        while (m_running) {
            MockSocket client = ::accept(m_fd, nullptr, nullptr);
            if (client == kInvalidMockSocket) {
                continue;
            }
            handleClient(client);
            CloseMockSocket(client);
        }
    }

    void handleClient(MockSocket client)
    {
        std::string request;
        char buffer[1024];
        while (request.find("\r\n\r\n") == std::string::npos) {
            int n = ::recv(client, buffer, sizeof(buffer), 0);
            if (n <= 0) {
                return;
            }
            request.append(buffer, static_cast<size_t>(n));
        }

        const size_t headerEnd = request.find("\r\n\r\n");
        const size_t contentLength = parseContentLength(request.substr(0, headerEnd));
        while (request.size() < headerEnd + 4 + contentLength) {
            int n = ::recv(client, buffer, sizeof(buffer), 0);
            if (n <= 0) {
                return;
            }
            request.append(buffer, static_cast<size_t>(n));
        }

        const std::string firstLine = request.substr(0, request.find("\r\n"));
        const std::string body = request.substr(headerEnd + 4, contentLength);
        std::string responseBody;
        int status = 200;

        if (firstLine.find("GET /root.xml ") == 0) {
            responseBody = rootDescription();
        } else if (firstLine.find("POST /control ") == 0) {
            responseBody = handleSoap(body, status);
        } else {
            status = 404;
            responseBody = "not found";
        }

        sendResponse(client, status, responseBody);
    }

    static size_t parseContentLength(const std::string &headers)
    {
        const std::string key = "Content-Length:";
        size_t pos = headers.find(key);
        if (pos == std::string::npos) {
            return 0;
        }
        pos += key.size();
        while (pos < headers.size() && headers[pos] == ' ') {
            ++pos;
        }
        return static_cast<size_t>(std::strtoul(headers.c_str() + pos, nullptr, 10));
    }

    std::string rootDescription() const
    {
        return
            "<?xml version=\"1.0\"?>"
            "<root>"
            "<device>"
            "<deviceType>urn:schemas-upnp-org:device:WANConnectionDevice:1</deviceType>"
            "<UDN>uuid:mock-upnp-gateway</UDN>"
            "<serviceList>"
            "<service>"
            "<serviceType>urn:schemas-upnp-org:service:WANIPConnection:1</serviceType>"
            "<controlURL>/control</controlURL>"
            "</service>"
            "</serviceList>"
            "</device>"
            "</root>";
    }

    std::string handleSoap(const std::string &body, int &status)
    {
        if (body.find("GetExternalIPAddress") != std::string::npos) {
            return envelope("<u:GetExternalIPAddressResponse>"
                            "<NewExternalIPAddress>203.0.113.10</NewExternalIPAddress>"
                            "</u:GetExternalIPAddressResponse>");
        }

        if (body.find("GetSpecificPortMappingEntry") != std::string::npos) {
            const std::string proto = tagValue(body, "NewProtocol");
            const uint16_t externalPort = static_cast<uint16_t>(std::strtoul(tagValue(body, "NewExternalPort").c_str(), nullptr, 10));
            std::lock_guard<std::mutex> lock(m_mutex);
            auto it = m_mappings.find(mappingKey(proto, externalPort));
            if (it == m_mappings.end()) {
                status = 500;
                return upnpError(std::to_string(kUpnpNoSuchEntryInArray), "NoSuchEntryInArray");
            }
            return mappingEntryResponse(it->second, "GetSpecificPortMappingEntryResponse");
        }

        if (body.find("AddPortMapping") != std::string::npos) {
            Mapping mapping;
            mapping.proto = tagValue(body, "NewProtocol");
            mapping.externalPort = static_cast<uint16_t>(std::strtoul(tagValue(body, "NewExternalPort").c_str(), nullptr, 10));
            mapping.internalPort = static_cast<uint16_t>(std::strtoul(tagValue(body, "NewInternalPort").c_str(), nullptr, 10));
            mapping.internalIp = tagValue(body, "NewInternalClient");
            mapping.description = tagValue(body, "NewPortMappingDescription");
            mapping.duration = std::strtoull(tagValue(body, "NewLeaseDuration").c_str(), nullptr, 10);
            addMapping(mapping);
            return envelope("<u:AddPortMappingResponse></u:AddPortMappingResponse>");
        }

        if (body.find("GetGenericPortMappingEntry") != std::string::npos) {
            const size_t index = static_cast<size_t>(std::strtoul(tagValue(body, "NewPortMappingIndex").c_str(), nullptr, 10));
            std::lock_guard<std::mutex> lock(m_mutex);
            if (index >= m_mappings.size()) {
                status = 500;
                return upnpError(std::to_string(kUpnpSpecifiedArrayIndexInvalid), "SpecifiedArrayIndexInvalid");
            }
            auto it = m_mappings.begin();
            std::advance(it, static_cast<long>(index));
            return mappingEntryResponse(it->second, "GetGenericPortMappingEntryResponse");
        }

        if (body.find("DeletePortMapping") != std::string::npos) {
            const std::string proto = tagValue(body, "NewProtocol");
            const uint16_t externalPort = static_cast<uint16_t>(std::strtoul(tagValue(body, "NewExternalPort").c_str(), nullptr, 10));
            std::lock_guard<std::mutex> lock(m_mutex);
            m_mappings.erase(mappingKey(proto, externalPort));
            return envelope("<u:DeletePortMappingResponse></u:DeletePortMappingResponse>");
        }

        status = 500;
        return upnpError("401", "InvalidAction");
    }

    static std::string tagValue(const std::string &body, const std::string &tag)
    {
        const std::string begin = "<" + tag + ">";
        const std::string end = "</" + tag + ">";
        size_t beginPos = body.find(begin);
        if (beginPos == std::string::npos) {
            return "";
        }
        beginPos += begin.size();
        const size_t endPos = body.find(end, beginPos);
        if (endPos == std::string::npos) {
            return "";
        }
        return body.substr(beginPos, endPos - beginPos);
    }

    static std::string mappingEntryResponse(const Mapping &mapping, const std::string &method)
    {
        std::ostringstream os;
        os << "<u:" << method << ">"
           << "<NewRemoteHost></NewRemoteHost>"
           << "<NewExternalPort>" << mapping.externalPort << "</NewExternalPort>"
           << "<NewProtocol>" << mapping.proto << "</NewProtocol>"
           << "<NewInternalPort>" << mapping.internalPort << "</NewInternalPort>"
           << "<NewInternalClient>" << mapping.internalIp << "</NewInternalClient>"
           << "<NewEnabled>1</NewEnabled>"
           << "<NewPortMappingDescription>" << mapping.description << "</NewPortMappingDescription>"
           << "<NewLeaseDuration>" << mapping.duration << "</NewLeaseDuration>"
           << "</u:" << method << ">";
        return envelope(os.str());
    }

    static std::string envelope(const std::string &body)
    {
        return "<?xml version=\"1.0\"?>"
               "<s:Envelope xmlns:s=\"http://schemas.xmlsoap.org/soap/envelope/\">"
               "<s:Body>" + body + "</s:Body>"
               "</s:Envelope>";
    }

    static std::string upnpError(const std::string &code, const std::string &description)
    {
        return envelope("<s:Fault><detail><UPnPError>"
                        "<errorCode>" + code + "</errorCode>"
                        "<errorDescription>" + description + "</errorDescription>"
                        "</UPnPError></detail></s:Fault>");
    }

    static std::string mappingKey(const std::string &proto, uint16_t externalPort)
    {
        return proto + ":" + std::to_string(externalPort);
    }

    static void sendResponse(MockSocket client, int status, const std::string &body)
    {
        const char *reason = status == 200 ? "OK" : "Error";
        std::ostringstream os;
        os << "HTTP/1.1 " << status << ' ' << reason << "\r\n"
           << "Content-Type: text/xml\r\n"
           << "Content-Length: " << body.size() << "\r\n"
           << "Connection: close\r\n"
           << "\r\n"
           << body;
        const std::string response = os.str();
        ::send(client, response.data(), static_cast<int>(response.size()), 0);
    }

    MockSocket m_fd{kInvalidMockSocket};
    uint16_t m_port{0};
    std::atomic<bool> m_running{false};
    std::thread m_thread;
    mutable std::mutex m_mutex;
    std::map<std::string, Mapping> m_mappings;
};

#endif // UPNPEV_TEST_MOCK_UPNP_SERVER_H
