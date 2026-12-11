/*************************************************************************
    > File Name: upnp_mapper.cpp
    > Author: hsz
    > Brief:
    > Created Time: 2025年09月10日 星期三 14时43分26秒
 ************************************************************************/

#include "upnp/mapper.h"

#include "http_client.h"
#include "upnp_logger.h"
#include "tinyxml2.h"

#define LOG_TAG "UPNP Mapper"

namespace eular {
namespace upnp {
static std::string EscapeXmlText(const std::string &text)
{
    std::string out;
    out.reserve(text.size());
    for (char ch : text) {
        switch (ch) {
        case '&':
            out += "&amp;";
            break;
        case '<':
            out += "&lt;";
            break;
        case '>':
            out += "&gt;";
            break;
        case '"':
            out += "&quot;";
            break;
        case '\'':
            out += "&apos;";
            break;
        default:
            out += ch;
            break;
        }
    }
    return out;
}

static std::string BuildSoapRequest(const std::string &method,
                                    const std::string &serviceType,
                                    const std::string &argument)
{
    std::string request = "<?xml version=\"1.0\"?>\n";
    request += "<s:Envelope\n";
    request += "    xmlns:s=\"http://schemas.xmlsoap.org/soap/envelope/\" s:encodingStyle=\"http://schemas.xmlsoap.org/soap/encoding/\">\n";
    request += "    <s:Body>\n";
    request += "        <u:" + method + " xmlns:u=\"" + serviceType + "\">" + argument + "</u:" + method + ">\n";
    request += "    </s:Body>\n";
    request += "</s:Envelope>";
    return request;
}

tinyxml2::XMLElement *FindElement(tinyxml2::XMLElement *root, const std::string &name)
{
    if (!root) {
        return nullptr;
    }

    if (root->Value() && root->Value() == name) {
        return root;
    }

    for (tinyxml2::XMLElement *child = root->FirstChildElement(); child; child = child->NextSiblingElement()) {
        tinyxml2::XMLElement *ret = FindElement(child, name);
        if (ret != nullptr) {
            return ret;
        }
    }

    return nullptr;
}

struct SpecificPortMappingEntryResponse {
    std::string InternalPort;
    std::string InternalClient;
    std::string Enabled;
    std::string PortMappingDescription;

    bool parse(const std::string& response) {
        tinyxml2::XMLDocument doc;
        if (doc.Parse(response.data(), response.size()) != tinyxml2::XML_SUCCESS) return false;

        if (doc.RootElement() == nullptr) return false;

        auto internalPortNode = FindElement(doc.RootElement(), "NewInternalPort");
        if (internalPortNode == nullptr || internalPortNode->GetText() == nullptr) {
            return false;
        }
        InternalPort = internalPortNode->GetText();

        auto internalClientNode = FindElement(doc.RootElement(), "NewInternalClient");
        if (internalClientNode == nullptr || internalClientNode->GetText() == nullptr) {
            return false;
        }
        InternalClient = internalClientNode->GetText();

        auto enabledNode = FindElement(doc.RootElement(), "NewEnabled");
        if (enabledNode == nullptr || enabledNode->GetText() == nullptr) {
            return false;
        }
        Enabled = enabledNode->GetText();

        auto portMappingDescriptionNode = FindElement(doc.RootElement(), "NewPortMappingDescription");
        if (portMappingDescriptionNode == nullptr || portMappingDescriptionNode->GetText() == nullptr) {
            return false;
        }
        PortMappingDescription = portMappingDescriptionNode->GetText();
        return true;
    }
};

Mapper::Mapper(ev::EventLoop *loop, const GatewayInfo &gateway) :
    m_loop(loop),
    m_gateway(gateway),
    m_alive(std::make_shared<bool>(true))
{
    m_httpClient = std::make_shared<http::AsyncClient>(loop->loop());
}

Mapper::~Mapper()
{
    if (m_alive) {
        *m_alive = false;
    }
    m_mapResultCB = nullptr;
    if (m_httpClient) {
        m_httpClient->cancel();
    }
}

void Mapper::mapPorts(const std::vector<MappedInfo> &tasks, MapResultCB &&cb)
{
    m_mapTasks = tasks;
    m_mappedPorts.clear();
    m_mapResultCB = std::move(cb);
    m_code = UpnpCode::OK;
    m_pathIndex = 0;
    m_serviceIndex = 0;
    startGatewayAttempt();
}

const std::vector<MappingStatus> &Mapper::getMappedPorts() const
{
    return m_mappedPorts;
}

void Mapper::stop(UpnpCode code)
{
    if (code != UpnpCode::OK && tryNextGatewayAttempt(code)) {
        return;
    }

    if (m_mapResultCB) {
        MapResultCB cb = std::move(m_mapResultCB);
        cb(code);
    }
}

void Mapper::startGatewayAttempt()
{
    if (m_gateway.paths.empty() || m_gateway.services.empty() ||
        m_pathIndex >= m_gateway.paths.size() || m_serviceIndex >= m_gateway.services.size()) {
        MapResultCB cb = std::move(m_mapResultCB);
        if (cb) {
            cb(m_code == UpnpCode::OK ? UpnpCode::InvalidParameter : m_code);
        }
        return;
    }

    const GatewayPath &path = m_gateway.paths[m_pathIndex];
    m_localHost = path.localIp;
    m_externalIp.clear();
    m_taskIndex = 0;
    m_mappedPorts.clear();
    m_httpClient->setLocalAddress(path.localIp);
    m_httpClient->setNic(path.interfaceName);
    doGetExternalIP();
}

bool Mapper::tryNextGatewayAttempt(UpnpCode code)
{
    m_code = code;
    ++m_serviceIndex;
    if (m_serviceIndex >= m_gateway.services.size()) {
        m_serviceIndex = 0;
        ++m_pathIndex;
    }
    if (m_pathIndex >= m_gateway.paths.size()) {
        return false;
    }
    startGatewayAttempt();
    return true;
}

void Mapper::doGetExternalIP()
{
    const std::string &serviceType = this->serviceType();
    const char *method = "GetExternalIPAddress";
    std::string action = '"' + serviceType + '#' + method + '"';
    std::string soapRequest = BuildSoapRequest(method, serviceType, "");

    m_httpClient->appendHeader("Connection", "Close");
    m_httpClient->appendHeader("Content-Type", "text/xml");
    m_httpClient->appendHeader("SOAPAction", action.c_str());
    std::weak_ptr<bool> alive = m_alive;
    m_httpClient->post(controlUrl(), soapRequest,
        [this, alive] (int code, const std::string &response) {
            auto flag = alive.lock();
            if (!flag || !*flag) {
                return;
            }

            if (code == HTTP_OK) {
                onGetExternalIPSuccess(response);
            } else {
                LOGW("http post '%s' not 200, code: %d", controlUrl().c_str(), code);
                onGetExternalIPFailed();
            }
        },
        [this, alive] (const std::string &error) {
            auto flag = alive.lock();
            if (!flag || !*flag) {
                return;
            }

            LOGE("http post '%s' failed, error: %s", controlUrl().c_str(), error.c_str());
            onGetExternalIPFailed();
        }
    );
}

void Mapper::onGetExternalIPSuccess(const std::string &httpResponse)
{
    tinyxml2::XMLDocument doc;
    tinyxml2::XMLError xmlError = doc.Parse(httpResponse.c_str(), httpResponse.size());
    if (xmlError != tinyxml2::XML_SUCCESS) {
        LOGE("GetExternalIPAddress parse response failed: %s", doc.ErrorIDToName(xmlError));
        LOGE("GetExternalIPAddress response: %s", httpResponse.c_str());
        stop(UpnpCode::GetExternalIPAddress_Error);
        return;
    }

    if (doc.RootElement() == nullptr) {
        LOGE("GetExternalIPAddress root element is null.");
        LOGE("GetExternalIPAddress response xml: %s", httpResponse.c_str());
        stop(UpnpCode::GetExternalIPAddress_Error);
        return;
    }

    auto *extIP = FindElement(doc.RootElement(), "NewExternalIPAddress");
    if (extIP == nullptr || extIP->GetText() == nullptr) {
        LOGE("GetExternalIPAddress NewExternalIPAddress element is null.");
        LOGE("GetExternalIPAddress response xml: %s", httpResponse.c_str());
        stop(UpnpCode::GetExternalIPAddress_Error);
        return;
    }

    m_externalIp = extIP->GetText();
    LOGI("GetExternalIPAddress external ip: %s", m_externalIp.c_str());

    m_taskIndex = 0;
    doMapping();
}

void Mapper::onGetExternalIPFailed()
{
    stop(UpnpCode::GetExternalIPAddress_Error);
}

void Mapper::doMapping()
{
    if (m_taskIndex >= m_mapTasks.size()) {
        stop(UpnpCode::OK);
        return;
    }

    doGetSpecificPortMappingEntry();
}

void Mapper::onMapFinished(UpnpCode code)
{
    if (m_taskIndex < m_mapTasks.size()) {
        const auto &tasks = m_mapTasks[m_taskIndex];
        MappingStatus status;
        status.status = code;
        status.proto = tasks.proto;
        status.controlUrl = controlUrl();
        status.serviceType = serviceType();
        status.externalIp = m_externalIp;
        status.internalIp = tasks.internalIp.empty() ? m_localHost : tasks.internalIp;
        status.description = tasks.description;
        status.path = m_gateway.paths[m_pathIndex];
        status.internalPort = tasks.internalPort;
        status.externalPort = tasks.externalPort;
        m_mappedPorts.emplace_back(std::move(status));
    }
}

void Mapper::doGetSpecificPortMappingEntry()
{
    const auto &task = m_mapTasks[m_taskIndex];
    LOGD("doGetSpecificPortMappingEntry() for (ExternalPort:%u Protocol:%s)", task.externalPort, task.proto == Protocol::TCP ? "TCP" : "UDP");

    const std::string serviceType = this->serviceType();
    const char *method = "GetSpecificPortMappingEntry";
    std::string action = '"' + serviceType + '#' + method + '"';

    std::string argument = "<NewRemoteHost></NewRemoteHost>";
    argument += "<NewExternalPort>" + std::to_string(task.externalPort) + "</NewExternalPort>";
    argument += "<NewProtocol>" + std::string(task.proto == Protocol::UDP ? "UDP" : "TCP") + "</NewProtocol>";

    std::string soapRequest = BuildSoapRequest(method, serviceType, argument);

    m_httpClient->appendHeader("Connection", "Close");
    m_httpClient->appendHeader("Content-Type", "text/xml");
    m_httpClient->appendHeader("SOAPAction", action.c_str());

    std::weak_ptr<bool> alive = m_alive;
    m_httpClient->post(controlUrl(), soapRequest,
        [this, alive] (int code, const std::string &response) {
            auto flag = alive.lock();
            if (!flag || !*flag) {
                return;
            }

            // NOTE 找不到此条映射时响应 500 状态码
            onGetSpecificPortMappingEntrySuccess(response);
        },
        [this, alive] (const std::string &error) {
            auto flag = alive.lock();
            if (!flag || !*flag) {
                return;
            }

            LOGE("http post '%s' failed, error: %s", controlUrl().c_str(), error.c_str());
            onGetSpecificPortMappingEntryFailed();
        }
    );
}

void Mapper::onGetSpecificPortMappingEntrySuccess(const std::string &httpResponse)
{
    MappedInfo &task = m_mapTasks[m_taskIndex];
    const std::string &targetIp = task.internalIp.empty() ? m_localHost : task.internalIp;

    SpecificPortMappingEntryResponse resp;
    if (resp.parse(httpResponse)) {
        if (resp.InternalClient == targetIp && resp.InternalPort == std::to_string(task.internalPort) &&
            resp.PortMappingDescription == task.description) { // 端口已经映射成功
            LOGI("ExternalPort:%u has been mapped successfully before.", task.externalPort);
            if (task.renewExisting) {
                doAddPortMapping();
            } else {
                onMapFinished(UpnpCode::OK);
                m_taskIndex++;
                doMapping();
            }
            return;
        } else { // Do not delete a mapping owned by another application or host.
            LOGW("(ExternalPort:%u Protocol:%s) has been mapped to (InternalIP:%s InternalPort:%s Description:%s), try %u",
                task.externalPort, task.proto == Protocol::TCP ? "TCP" : "UDP",
                resp.InternalClient.c_str(), resp.InternalPort.c_str(), resp.PortMappingDescription.c_str(), task.externalPort + 1);
            if (task.externalPort == UINT16_MAX) {
                LOGE("ExternalPort reaches upper limit, stop retrying.");
                onMapFinished(UpnpCode::PortIsOccupied);
                ++m_taskIndex;
                doMapping();
                return;
            }
            ++task.externalPort;
            doGetSpecificPortMappingEntry();
        }
    } else { // 找不到此条映射
        if (httpResponse.find("NoSuchEntryInArray") == std::string::npos) {
            LOGE("Parse response failed but with http response code 200. body: %s", httpResponse.c_str());
        } else {
            LOGW("The specified external port(%u) does not exist, start mapping ports.", task.externalPort);
        }
        doAddPortMapping();
    }
}

void Mapper::onGetSpecificPortMappingEntryFailed()
{
    stop(UpnpCode::GetPortMappingEntry_Error);
}

void Mapper::doAddPortMapping()
{
    MappedInfo &task = m_mapTasks[m_taskIndex];
    const std::string &targetIp = task.internalIp.empty() ? m_localHost : task.internalIp;

    const std::string serviceType = this->serviceType();
    const char *method = "AddPortMapping";
    std::string action = '"' + serviceType + '#' + method + '"';

    std::string protocol = task.proto == Protocol::UDP ? "UDP" : "TCP";
    LOGI("Mapping (ExternalPort:%d Protocol:%s InternalIP:%s Port:%d Description:%s)",
        task.externalPort, protocol.c_str(), targetIp.c_str(), task.internalPort, task.description.c_str());

    std::string argument = "<NewRemoteHost></NewRemoteHost>";
    argument += "<NewExternalPort>" + std::to_string(task.externalPort) + "</NewExternalPort>";
    argument += "<NewProtocol>" + protocol + "</NewProtocol>";
    argument += "<NewInternalPort>" + std::to_string(task.internalPort) + "</NewInternalPort>";
    argument += "<NewInternalClient>" + EscapeXmlText(targetIp) + "</NewInternalClient>";
    argument += "<NewEnabled>1</NewEnabled>";
    argument += "<NewPortMappingDescription>" + EscapeXmlText(task.description) + "</NewPortMappingDescription>";
    argument += "<NewLeaseDuration>" + std::to_string(task.duration) + "</NewLeaseDuration>";

    std::string soapRequest = BuildSoapRequest(method, serviceType, argument);

    m_httpClient->appendHeader("Connection", "Close");
    m_httpClient->appendHeader("Content-Type", "text/xml");
    m_httpClient->appendHeader("SOAPAction", action.c_str());

    std::weak_ptr<bool> alive = m_alive;
    m_httpClient->post(controlUrl(), soapRequest,
        [this, alive] (int code, const std::string &response) {
            auto flag = alive.lock();
            if (!flag || !*flag) {
                return;
            }

            if (code == HTTP_OK) {
                onAddPortMappingSuccess();
            } else {
                auto &task = m_mapTasks[m_taskIndex];
                LOGE("AddPortMapping(ExternalPort: %u) failed. http response code: %d, body: %s", task.externalPort, code, response.c_str());

                stop(UpnpCode::AddPortMapping_Error);
            }
        },
        [this, alive] (const std::string &error) {
            auto flag = alive.lock();
            if (!flag || !*flag) {
                return;
            }

            LOGE("http post '%s' failed, error: %s", controlUrl().c_str(), error.c_str());
            stop(UpnpCode::AddPortMapping_Error);
        }
    );
}

void Mapper::onAddPortMappingSuccess()
{
    const auto &task = m_mapTasks[m_taskIndex];
    LOGI("AddPortMapping(ExternalPort: %u) success.", task.externalPort);
    onMapFinished(UpnpCode::OK);

    ++m_taskIndex;
    doMapping();
}

void Mapper::onAddPortMappingFailed()
{
    onMapFinished(UpnpCode::AddPortMapping_Error);
}

void Mapper::doDeletePortMapping()
{
    MappedInfo &task = m_mapTasks[m_taskIndex];

    const std::string serviceType = this->serviceType();
    const char *method = "DeletePortMapping";
    std::string action = '"' + serviceType + '#' + method + '"';

    std::string protocol = task.proto == Protocol::UDP ? "UDP" : "TCP";
    LOGI("DeletePortMapping(ExternalPort: %u Protocol:%s).", task.externalPort, protocol.c_str());

    std::string argument = "<NewRemoteHost></NewRemoteHost>";
    argument += "<NewExternalPort>" + std::to_string(task.externalPort) + "</NewExternalPort>";
    argument += "<NewProtocol>" + protocol + "</NewProtocol>";

    std::string soapRequest = BuildSoapRequest(method, serviceType, argument);
    m_httpClient->appendHeader("Connection", "Close");
    m_httpClient->appendHeader("Content-Type", "text/xml");
    m_httpClient->appendHeader("SOAPAction", action.c_str());

    std::weak_ptr<bool> alive = m_alive;
    m_httpClient->post(controlUrl(), soapRequest,
        [this, alive] (int code, const std::string &response) {
            auto flag = alive.lock();
            if (!flag || !*flag) {
                return;
            }

            if (code == HTTP_OK) {
                onDeletePortMappingSuccess();
            } else {
                auto &task = m_mapTasks[m_taskIndex];
                LOGE("DeletePortMapping(ExternalPort: %u) failed. http response code: %d, body: %s", task.externalPort, code, response.c_str());
                stop(UpnpCode::DeletePortMapping_Error);
            }
        },
        [this, alive] (const std::string &error) {
            auto flag = alive.lock();
            if (!flag || !*flag) {
                return;
            }

            LOGE("http post '%s' failed, error: %s", controlUrl().c_str(), error.c_str());
            stop(UpnpCode::DeletePortMapping_Error);
        }
    );
}

void Mapper::onDeletePortMappingSuccess()
{
    const auto &task = m_mapTasks[m_taskIndex];
    LOGI("DeletePortMapping(ExternalPort: %u) success.", task.externalPort);
    doAddPortMapping();
}

void Mapper::onDeletePortMappingFailed()
{
    onMapFinished(UpnpCode::DeletePortMapping_Error);
}

const std::string &Mapper::controlUrl() const
{
    return m_gateway.services[m_serviceIndex].controlUrl;
}

const std::string &Mapper::serviceType() const
{
    return m_gateway.services[m_serviceIndex].serviceType;
}

} // namespace upnp
} // namespace eular
