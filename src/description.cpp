/*************************************************************************
    > File Name: description.cpp
    > Author: hsz
    > Brief:
    > Created Time: 2025年09月11日 星期四 11时07分55秒
 ************************************************************************/

#include "description.h"

#include <set>

#include "http_client.h"
#include "upnp_logger.h"
#include "tinyxml2.h"

#define LOG_TAG "UPNP Description"

namespace eular {
namespace upnp {

static const char* kDeviceTypes[] = {
    "urn:schemas-upnp-org:device:WANConnectionDevice:1",
    "urn:schemas-upnp-org:device:WANConnectionDevice:2",
    "urn:schemas-upnp-org:device:WANConnectionDevice:3",
};
static const char* kWANDeviceTypes[] = {
    "urn:schemas-upnp-org:device:WANDevice:1",
    "urn:schemas-upnp-org:device:WANDevice:2",
    "urn:schemas-upnp-org:device:WANDevice:3",
};
static const char* kCIFServiceTypes[] = {
    "urn:schemas-upnp-org:service:WANCommonInterfaceConfig:1",
    "urn:schemas-upnp-org:service:WANCommonInterfaceConfig:2",
    "urn:schemas-upnp-org:service:WANCommonInterfaceConfig:3",
};
static const char* kServiceTypes[] = {
    "urn:schemas-upnp-org:service:WANIPConnection:1",
    "urn:schemas-upnp-org:service:WANIPConnection:2",
    "urn:schemas-upnp-org:service:WANIPConnection:3",
    "urn:schemas-upnp-org:service:WANPPPConnection:1",
    "urn:schemas-upnp-org:service:WANPPPConnection:2",
    "urn:schemas-upnp-org:service:WANPPPConnection:3",
};

static void FindAllDeviceNodes(tinyxml2::XMLNode* deviceNode,
                               const std::string& deviceType,
                               std::set<tinyxml2::XMLNode*>& deviceNodes)
{
    if (deviceNode == nullptr) {
        return;
    }

    // check self
    auto deviceType_node = deviceNode->FirstChildElement("deviceType");
    if (deviceType_node && deviceType_node->GetText() && deviceType_node->GetText() == deviceType) {
        deviceNodes.emplace(deviceNode);
    }

    // check next sibling
    auto next_deviceNode = deviceNode->NextSiblingElement("device");
    if (next_deviceNode) {
        FindAllDeviceNodes(next_deviceNode, deviceType, deviceNodes);
    }

    // check children
    auto deviceList_node = deviceNode->FirstChildElement("deviceList");
    if (deviceList_node) {
        FindAllDeviceNodes(deviceList_node->FirstChildElement("device"), deviceType, deviceNodes);
    }
}

static void FindAllServiceNodes(tinyxml2::XMLNode* serviceNode,
                                const std::string& serviceType,
                                std::set<tinyxml2::XMLNode*>& serviceNodes) {
    if (serviceNode == nullptr) {
        return;
    }

    for (auto node = serviceNode; node != nullptr; node = node->NextSiblingElement("service")) {
        auto serviceType_node = node->FirstChildElement("serviceType");
        if (serviceType_node && serviceType_node->GetText() && serviceType_node->GetText() == serviceType) {
            serviceNodes.emplace(node);
        }
    }
}

static std::string BuildURL(const std::string& urlBase, const std::string& location, const std::string& url) {
    if (url.compare(0, 7, "http://") == 0) {
        return url;
    }

    if (!urlBase.empty()) {
        return urlBase + url;
    } else {
        auto desc_base_end = location.find('/', 7);
        if (desc_base_end != std::string::npos) {
            return location.substr(0, desc_base_end) + url;
        }

        return location + url;
    }
}

Description::Description(ev::EventLoop *loop) :
    m_loop(loop),
    m_alive(std::make_shared<bool>(true))
{
    m_client = new http::AsyncClient(loop->loop());
}

Description::~Description()
{
    if (m_alive) {
        *m_alive = false;
    }
    m_resultCB = nullptr;
    delete m_client;
}

void Description::setNic(const std::string &nic)
{
    m_client->setNic(nic);
}

void Description::setLocalAddress(const std::string &address)
{
    m_client->setLocalAddress(address);
}

void Description::start(const std::string &location, ResultCB &&cb)
{
    m_resultCB = std::move(cb);
    m_location = location;
    m_udn.clear();

    m_services.clear();
    m_currentService.control_url.clear();
    m_currentService.service_type.clear();
    m_cifService = {};

    std::weak_ptr<bool> alive = m_alive;
    m_client->get(location,
        [this, alive] (int32_t code, const std::string &data) {
            auto flag = alive.lock();
            if (!flag || !*flag) {
                return;
            }

            if (code == HTTP_OK) {
                UpnpCode code = parseServices(data);
                if (code == UpnpCode::OK) {
                    stop(UpnpCode::OK);
                } else {
                    stop(code);
                }
            } else {
                stop(UpnpCode::DescriptionNotFound);
            }
        },
        [this, alive] (const std::string &data) {
            auto flag = alive.lock();
            if (!flag || !*flag) {
                return;
            }

            LOGE("description not found. %s", data.c_str());
            stop(UpnpCode::DescriptionNotFound);
        }
    );
}

bool Description::nextService()
{
    if (m_services.empty()) {
        m_currentService = {};
        return false;
    }

    m_currentService = std::move(m_services.front());
    m_services.pop_front();
    return true;
}

void Description::stop(UpnpCode code)
{
    m_code = code;
    ResultCB cb = std::move(m_resultCB);
    if (cb) {
        cb();
    }
}

UpnpCode Description::parseServices(const std::string &responseBody)
{
    tinyxml2::XMLDocument doc;
    tinyxml2::XMLError status = doc.Parse(responseBody.c_str(), responseBody.size());
    if (status != tinyxml2::XML_SUCCESS) {
        LOGE("parse xml failed. [%d,%s]", (int32_t)status, tinyxml2::XMLDocument::ErrorIDToName(status));
        return UpnpCode::InvalidDescription;
    }

    tinyxml2::XMLElement *root = doc.FirstChildElement("root");
    if (root == nullptr) {
        LOGE("root node is null.");
        return UpnpCode::InvalidDescription;
    }

    tinyxml2::XMLElement *device = root->FirstChildElement("device");
    if (device != nullptr) {
        tinyxml2::XMLElement *udn = device->FirstChildElement("UDN");
        if (udn != nullptr && udn->GetText() != nullptr) {
            m_udn = udn->GetText();
        }
    }

    std::string urlBase;
    tinyxml2::XMLElement *urlBaseNode = root->FirstChildElement("URLBase");
    if (urlBaseNode != nullptr) {
        urlBase = urlBaseNode->GetText();
        while (!urlBase.empty() && urlBase.back() == '/') {
            urlBase.pop_back();
        }
    }

    for (const auto &deviceType : kDeviceTypes) {
        std::set<tinyxml2::XMLNode*> deviceNodes;
        FindAllDeviceNodes(root->FirstChildElement("device"), deviceType, deviceNodes);
        if (deviceNodes.empty()) {
            continue;
        }

        for (const auto &deviceNode : deviceNodes) {
            auto serviceListNode = deviceNode->FirstChildElement("serviceList");
            if (serviceListNode == nullptr) {
                continue;
            }

            for (const auto &serviceType : kServiceTypes) {
                std::set<tinyxml2::XMLNode*> serviceNodes;
                FindAllServiceNodes(serviceListNode->FirstChildElement("service"), serviceType, serviceNodes);
                if (serviceNodes.empty()) {
                    continue;
                }

                for (const auto &serviceNode : serviceNodes) {
                    auto controlURLNode = serviceNode->FirstChildElement("controlURL");
                    if (controlURLNode == nullptr || controlURLNode->GetText() == nullptr) {
                        continue;
                    }

                    std::string controlURL = BuildURL(urlBase, m_location, controlURLNode->GetText());
                    LOGI("control url: %s, service type: %s", controlURL.c_str(), serviceType);
                    m_services.emplace_back(Service{controlURL, serviceType});
                }
            }
        }
    }

    m_cifService = {};
    for (const auto &deviceType : kWANDeviceTypes) {
        std::set<tinyxml2::XMLNode*> deviceNodes;
        FindAllDeviceNodes(root->FirstChildElement("device"), deviceType, deviceNodes);
        if (deviceNodes.empty()) {
            continue;
        }

        for (const auto &deviceNode : deviceNodes) {
            auto serviceListNode = deviceNode->FirstChildElement("serviceList");
            if (serviceListNode == nullptr) {
                continue;
            }

            for (const auto &serviceType : kCIFServiceTypes) {
                std::set<tinyxml2::XMLNode*> serviceNodes;
                FindAllServiceNodes(serviceListNode->FirstChildElement("service"), serviceType, serviceNodes);
                if (serviceNodes.empty()) {
                    continue;
                }

                for (const auto &serviceNode : serviceNodes) {
                    auto controlURLNode = serviceNode->FirstChildElement("controlURL");
                    if (controlURLNode == nullptr || controlURLNode->GetText() == nullptr) {
                        continue;
                    }

                    std::string controlURL = BuildURL(urlBase, m_location, controlURLNode->GetText());
                    LOGI("cif control url: %s, service type: %s", controlURL.c_str(), serviceType);
                    m_cifService = Service{controlURL, serviceType};
                    break;
                }
                if (!m_cifService.control_url.empty()) {
                    break;
                }
            }
            if (!m_cifService.control_url.empty()) {
                break;
            }
        }
        if (!m_cifService.control_url.empty()) {
            break;
        }
    }

    if (m_services.empty()) {
        return UpnpCode::InvalidDescription;
    }

    return UpnpCode::OK;
}
} // namespace upnp
} // namespace eular
