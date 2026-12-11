/*************************************************************************
    > File Name: unmapper.cpp
    > Author: hsz
    > Brief:
    > Created Time: 2025年09月24日 星期三 16时58分54秒
 ************************************************************************/

#include "upnp/unmapper.h"

#include <cerrno>
#include <cctype>
#include <cstdlib>
#include <limits>
#if defined(_WIN32)
#include <string.h>
#else
#include <strings.h>
#endif

#include "tinyxml2.h"
#include "http_client.h"
#include "upnp_logger.h"

#define LOG_TAG "UPNP UnMapper"

namespace eular {
namespace upnp {

static int CaseInsensitiveCompare(const char *left, const char *right)
{
#if defined(_WIN32)
    return _stricmp(left, right);
#else
    return strcasecmp(left, right);
#endif
}

enum UpnpDeviceErrorCode : int32_t {
    // UPnP Device Architecture SOAP errors.
    kUpnpInvalidAction = 401,
    kUpnpInvalidArgs = 402,
    kUpnpActionFailed = 501,
    kUpnpArgumentValueInvalid = 600,
    kUpnpArgumentValueOutOfRange = 601,
    kUpnpOptionalActionNotImplemented = 602,
    kUpnpOutOfMemory = 603,
    kUpnpHumanInterventionRequired = 604,
    kUpnpStringArgumentTooLong = 605,

    // InternetGatewayDevice WANIPConnection/WANPPPConnection errors.
    kUpnpSpecifiedArrayIndexInvalid = 713,
    kUpnpNoSuchEntryInArray = 714,
    kUpnpWildCardNotPermittedInSrcIp = 715,
    kUpnpWildCardNotPermittedInExtPort = 716,
    kUpnpConflictInMappingEntry = 718,
    kUpnpSamePortValuesRequired = 724,
    kUpnpOnlyPermanentLeasesSupported = 725,
    kUpnpRemoteHostOnlySupportsWildcard = 726,
    kUpnpExternalPortOnlySupportsWildcard = 727,
    kUpnpNoPortMapsAvailable = 728,
    kUpnpConflictWithOtherMechanisms = 729,
    kUpnpInternalPortWildcardingNotAllowed = 732,
};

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

static bool ParseUint64(const char *text, uint64_t &value)
{
    if (text == nullptr || *text == '\0' || *text == '-') {
        return false;
    }

    errno = 0;
    char *end = nullptr;
    unsigned long long parsed = std::strtoull(text, &end, 10);
    if (errno == ERANGE || end == text) {
        return false;
    }

    while (*end != '\0') {
        if (!std::isspace(static_cast<unsigned char>(*end))) {
            return false;
        }
        ++end;
    }

    value = static_cast<uint64_t>(parsed);
    return true;
}

static bool ParseUint16(const char *text, uint16_t &value)
{
    uint64_t parsed = 0;
    if (!ParseUint64(text, parsed) || parsed > (std::numeric_limits<uint16_t>::max)()) {
        return false;
    }

    value = static_cast<uint16_t>(parsed);
    return true;
}

tinyxml2::XMLElement *FindElement(tinyxml2::XMLElement *root, const std::string &name);

int32_t HttpResponseToMappedPortEntry(const std::string &response, MappedPortEntry &entry)
{
    tinyxml2::XMLDocument doc;
    if (doc.Parse(response.c_str(), response.size()) != tinyxml2::XML_SUCCESS) {
        LOGE("parse response error: %s", doc.ErrorName());
        return UpnpCode::XMLParseError;
    }

    if (doc.RootElement() == nullptr) {
        LOGE("root element is null");
        return UpnpCode::InvalidXMLResponse;
    }

    auto errorCodeNode = FindElement(doc.RootElement(), "errorCode");
    if (errorCodeNode != nullptr) {
        const char *errorCodeText = errorCodeNode->GetText();
        if (errorCodeText == nullptr) {
            return UpnpCode::XMLNoSpecificElement;
        }
        int32_t errorCode = std::atoi(errorCodeText);
        return errorCode;
    }

    auto newProtocolNode = FindElement(doc.RootElement(), "NewProtocol");
    if (newProtocolNode == nullptr || newProtocolNode->GetText() == nullptr) {
        LOGE("newProtocolNode is null or text is null");
        return UpnpCode::XMLNoSpecificElement;
    }
    entry.proto = CaseInsensitiveCompare(newProtocolNode->GetText(), "TCP") == 0 ? Protocol::TCP : Protocol::UDP;

    auto newExternalPortNode = FindElement(doc.RootElement(), "NewExternalPort");
    if (newExternalPortNode == nullptr || newExternalPortNode->GetText() == nullptr) {
        LOGE("newExternalPortNode is null or text is null");
        return UpnpCode::XMLNoSpecificElement;
    }
    if (!ParseUint16(newExternalPortNode->GetText(), entry.externalPort)) {
        LOGE("invalid NewExternalPort: %s", newExternalPortNode->GetText());
        return UpnpCode::InvalidXMLResponse;
    }

    auto newInternalPortNode = FindElement(doc.RootElement(), "NewInternalPort");
    if (newInternalPortNode == nullptr || newInternalPortNode->GetText() == nullptr) {
        LOGE("newInternalPortNode is null or text is null");
        return UpnpCode::XMLNoSpecificElement;
    }
    if (!ParseUint16(newInternalPortNode->GetText(), entry.internalPort)) {
        LOGE("invalid NewInternalPort: %s", newInternalPortNode->GetText());
        return UpnpCode::InvalidXMLResponse;
    }

    auto newPortMappingDescriptionNode = FindElement(doc.RootElement(), "NewPortMappingDescription");
    if (newPortMappingDescriptionNode == nullptr || newPortMappingDescriptionNode->GetText() == nullptr) {
        LOGE("newPortMappingDescriptionNode is null or text is null");
        return UpnpCode::XMLNoSpecificElement;
    }
    entry.description = newPortMappingDescriptionNode->GetText();

    auto newInternalClientNode = FindElement(doc.RootElement(), "NewInternalClient");
    if (newInternalClientNode == nullptr || newInternalClientNode->GetText() == nullptr) {
        LOGE("newInternalClientNode is null or text is null");
        return UpnpCode::XMLNoSpecificElement;
    }
    entry.internalIp = newInternalClientNode->GetText();

    auto newLeaseDurationNode = FindElement(doc.RootElement(), "NewLeaseDuration");
    if (newLeaseDurationNode == nullptr || newLeaseDurationNode->GetText() == nullptr) {
        LOGE("newLeaseDurationNode is null or text is null");
        return UpnpCode::XMLNoSpecificElement;
    }
    if (!ParseUint64(newLeaseDurationNode->GetText(), entry.duration)) {
        LOGE("invalid NewLeaseDuration: %s", newLeaseDurationNode->GetText());
        return UpnpCode::InvalidXMLResponse;
    }

    return UpnpCode::OK;
}

UnMapper::UnMapper(ev::EventLoop *loop, FinishCallback &&cb) :
    m_loop(loop),
    m_finishCallback(std::move(cb)),
    m_alive(std::make_shared<bool>(true))
{
    m_httpClient = std::make_shared<http::AsyncClient>(loop->loop());
}

UnMapper::~UnMapper()
{
    if (m_alive) {
        *m_alive = false;
    }
    m_finishCallback = nullptr;
    if (m_httpClient) {
        m_httpClient->cancel();
    }
    LOGI("UnMapper::~UnMapper");
}

void UnMapper::setNicName(const std::string &name)
{
    m_httpClient->setNic(name);
}

void UnMapper::setLocalAddress(const std::string &address)
{
    m_httpClient->setLocalAddress(address);
}

void UnMapper::cleanMappedPorts(const std::vector<UnMapInfo> &tasks)
{
    if (m_controlUrl.empty() || m_serviceType.empty()) {
        LOGW("controlUrl or serviceType is empty");
        stop(UpnpCode::InvalidParameter);
        return;
    }

    m_tasks = tasks;
    m_mappedIndex = 0;
    m_taskIndex = 0;
    doGetGenericPortMappingEntry();
}

void UnMapper::cleanMappedPorts(const std::vector<MappingStatus> &mappings)
{
    if (mappings.empty()) {
        stop(UpnpCode::InvalidParameter);
        return;
    }

    const MappingStatus &first = mappings.front();
    std::vector<UnMapInfo> tasks;
    tasks.reserve(mappings.size());
    for (const auto &mapping : mappings) {
        if (mapping.controlUrl != first.controlUrl || mapping.serviceType != first.serviceType ||
            mapping.path.localIp != first.path.localIp || mapping.path.interfaceName != first.path.interfaceName) {
            stop(UpnpCode::InvalidParameter);
            return;
        }
        tasks.push_back({mapping.proto, mapping.externalPort, mapping.description, UpnpCode::OK,
                         mapping.internalIp, mapping.internalPort});
    }

    setControlUrl(first.controlUrl);
    setServiceType(first.serviceType);
    setLocalAddress(first.path.localIp);
    setNicName(first.path.interfaceName);
    cleanMappedPorts(tasks);
}

void UnMapper::deletePorts(const std::vector<UnMapInfo> &tasks)
{
    if (m_controlUrl.empty() || m_serviceType.empty()) {
        LOGW("controlUrl or serviceType is empty");
        stop(UpnpCode::InvalidParameter);
        return;
    }

    if (tasks.empty()) {
        stop(UpnpCode::OK);
        return;
    }

    m_tasks = tasks;
    m_taskIndex = 0;
    doDeletePortMappingDirect();
}

const std::vector<UnMapInfo> &UnMapper::getTasksStatus()
{
    return m_tasks;
}

const std::map<uint32_t, MappedPortEntry> &UnMapper::getMappedPorts()
{
    return m_mappedPorts;
}

bool UnMapper::hasMappedPorts(Protocol proto, uint16_t externalPort) const
{
    if (proto == Protocol::UDP) {
        return m_mappedPortsUdp.find(externalPort) != m_mappedPortsUdp.end();
    } else {
        return m_mappedPortsTcp.find(externalPort) != m_mappedPortsTcp.end();
    }
}

void UnMapper::stop(int32_t status)
{
    FinishCallback cb = std::move(m_finishCallback);
    if (cb) {
        cb(this, status);
    }
}

void UnMapper::doGetGenericPortMappingEntry()
{
    const char *method = "GetGenericPortMappingEntry";
    std::string action = '"' + m_serviceType + '#' + method + '"';

    std::string argument = "<NewPortMappingIndex>" + std::to_string(m_mappedIndex) + "</NewPortMappingIndex>";
    std::string soapRequest = BuildSoapRequest(method, m_serviceType, argument);

    LOGI("begin to get index %zu", m_mappedIndex);

    m_httpClient->appendHeader("Connection", "close");
    m_httpClient->appendHeader("SOAPAction", action);
    m_httpClient->appendHeader("Content-Type", "text/xml;");
    std::weak_ptr<bool> alive = m_alive;
    m_httpClient->post(m_controlUrl, soapRequest,
        [this, alive] (int code, const std::string &response) {
            auto flag = alive.lock();
            if (!flag || !*flag) {
                return;
            }

            LOGD("http post success, code: %d, response: %s", code, response.c_str());
            onGetGenericPortMappingEntrySuccess(response);
        },
        [this, alive] (const std::string &error) {
            auto flag = alive.lock();
            if (!flag || !*flag) {
                return;
            }

            LOGE("http post error: %s", error.c_str());
            onGetGenericPortMappingEntryError();
        }
    );
}

void UnMapper::onGetGenericPortMappingEntrySuccess(const std::string &response)
{
    MappedPortEntry entry;
    int32_t code = HttpResponseToMappedPortEntry(response, entry);
    if (code != UpnpCode::OK) {
        if (code == kUpnpSpecifiedArrayIndexInvalid || code == kUpnpNoSuchEntryInArray) {
            if (m_tasks.empty()) {
                stop(UpnpCode::OK);
            } else {
                doDeletePortMapping();
            }
            return;
        }

        LOGE("parse response error, code: %d", code);
        m_mappedIndex++;
        doGetGenericPortMappingEntry();
        return;
    }

    m_mappedPorts.insert(std::make_pair(m_mappedIndex, entry));

    if (entry.proto == Protocol::UDP) {
        m_mappedPortsUdp[entry.externalPort] = entry;
    } else {
        m_mappedPortsTcp[entry.externalPort] = entry;
    }

    m_mappedIndex++;
    doGetGenericPortMappingEntry();
}

void UnMapper::onGetGenericPortMappingEntryError()
{
    stop(UpnpCode::GetGenericPortMappingEntry_Error);
}

void UnMapper::doDeletePortMapping()
{
    while (m_taskIndex < m_tasks.size()) {
        UnMapInfo &task = m_tasks[m_taskIndex];
        const MappedPortEntry *pEntry = nullptr;
        const std::map<uint16_t, MappedPortEntry> *pMappedPorts = nullptr;
        if (task.proto == Protocol::UDP) {
            pMappedPorts = &m_mappedPortsUdp;
        } else {
            pMappedPorts = &m_mappedPortsTcp;
        }

        auto it = pMappedPorts->find(task.externalPort);
        if (it == pMappedPorts->end()) {
            m_taskIndex++;
            task.status = UpnpCode::NotFound;
            continue;
        }

        pEntry = &it->second;

        if (!checkSame(task, *pEntry)) {
            m_taskIndex++;
            task.status = UpnpCode::MappedPortInconsistent;
            continue;
        }

        LOGI("begin to delete mapped port: %s %u->%s:%u (Description: '%s', LeaseDuration: %u)",
              pEntry->proto == Protocol::UDP ? "UDP" : "TCP",
              pEntry->externalPort,
              pEntry->internalIp.c_str(),
              pEntry->internalPort,
              pEntry->description.c_str(),
              (uint32_t)pEntry->duration);
            
        const char *method = "DeletePortMapping";
        std::string action = '"' + m_serviceType + '#' + method + '"';

        std::string argument = "<NewRemoteHost></NewRemoteHost>";
        argument += "<NewExternalPort>" + std::to_string(pEntry->externalPort) + "</NewExternalPort>";
        argument += "<NewProtocol>" + std::string(pEntry->proto == Protocol::UDP ? "UDP" : "TCP") + "</NewProtocol>";

        std::string soapRequest = BuildSoapRequest(method, m_serviceType, argument);
        m_httpClient->appendHeader("Connection", "close");
        m_httpClient->appendHeader("SOAPAction", action);
        m_httpClient->appendHeader("Content-Type", "text/xml;");
        std::weak_ptr<bool> alive = m_alive;
        m_httpClient->post(m_controlUrl, soapRequest,
            [this, alive] (int code, const std::string &response) {
                auto flag = alive.lock();
                if (!flag || !*flag) {
                    return;
                }

                LOGD("http post success, code: %d, response: %s", code, response.c_str());
                if (code == HTTP_OK) {
                    onDeletePortMappingSuccess();
                } else {
                    LOGE("http response not 200, code: %d", code);
                    onDeletePortMappingError(UpnpCode::BindFail);
                }
            },
            [this, alive] (const std::string &error) {
                auto flag = alive.lock();
                if (!flag || !*flag) {
                    return;
                }

                LOGE("http post error: %s", error.c_str());
                onDeletePortMappingError(UpnpCode::HttpPostError);
            }
        );
        break;
    }

    if (m_taskIndex >= m_tasks.size()) {
        stop(UpnpCode::OK);
        return;
    }
}

void UnMapper::onDeletePortMappingSuccess()
{
    UnMapInfo &task = m_tasks[m_taskIndex];
    LOGI("delete mapped port success: %s %u", task.proto == Protocol::UDP ? "UDP" : "TCP", task.externalPort);

    if (task.proto == Protocol::UDP) {
        m_mappedPortsUdp.erase(task.externalPort);
    } else {
        m_mappedPortsTcp.erase(task.externalPort);
    }

    task.status = UpnpCode::OK;
    m_taskIndex++;
    doDeletePortMapping();
}

void UnMapper::onDeletePortMappingError(int32_t code)
{
    m_tasks[m_taskIndex].status = (UpnpCode)code;
    m_taskIndex++;
    doDeletePortMapping();
}

void UnMapper::doDeletePortMappingDirect()
{
    if (m_taskIndex >= m_tasks.size()) {
        stop(UpnpCode::OK);
        return;
    }

    const UnMapInfo &task = m_tasks[m_taskIndex];
    const char *method = "DeletePortMapping";
    std::string action = '"' + m_serviceType + '#' + method + '"';

    std::string argument = "<NewRemoteHost></NewRemoteHost>";
    argument += "<NewExternalPort>" + std::to_string(task.externalPort) + "</NewExternalPort>";
    argument += "<NewProtocol>" + std::string(task.proto == Protocol::UDP ? "UDP" : "TCP") + "</NewProtocol>";

    std::string soapRequest = BuildSoapRequest(method, m_serviceType, argument);
    m_httpClient->appendHeader("Connection", "close");
    m_httpClient->appendHeader("SOAPAction", action);
    m_httpClient->appendHeader("Content-Type", "text/xml;");
    std::weak_ptr<bool> alive = m_alive;
    m_httpClient->post(m_controlUrl, soapRequest,
        [this, alive] (int code, const std::string &response) {
            auto flag = alive.lock();
            if (!flag || !*flag) {
                return;
            }

            if (code == HTTP_OK) {
                m_tasks[m_taskIndex].status = UpnpCode::OK;
            } else {
                if (response.find("NoSuchEntryInArray") != std::string::npos ||
                    response.find("714") != std::string::npos) {
                    m_tasks[m_taskIndex].status = UpnpCode::NotFound;
                } else {
                    m_tasks[m_taskIndex].status = UpnpCode::DeletePortMapping_Error;
                }
            }
            ++m_taskIndex;
            doDeletePortMappingDirect();
        },
        [this, alive] (const std::string &error) {
            auto flag = alive.lock();
            if (!flag || !*flag) {
                return;
            }
            m_tasks[m_taskIndex].status = UpnpCode::HttpPostError;
            ++m_taskIndex;
            doDeletePortMappingDirect();
        }
    );
}

bool UnMapper::checkSame(const UnMapInfo &task, const MappedPortEntry &entry)
{
    if ((!task.internalIp.empty() && task.internalIp != entry.internalIp) ||
        (task.internalPort != 0 && task.internalPort != entry.internalPort)) {
        return false;
    }
    if (task.description.empty()) {
        return (task.proto == entry.proto && task.externalPort == entry.externalPort);
    }

    return (task.proto == entry.proto &&
            task.externalPort == entry.externalPort &&
            task.description == entry.description);
}
} // namespace upnp
} // namespace eular
