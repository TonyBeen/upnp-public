/*************************************************************************
    > File Name: code.h
    > Author: hsz
    > Brief:
    > Created Time: 2025年09月10日 星期三 15时32分23秒
 ************************************************************************/

#ifndef __UPNP_CODE_H__
#define __UPNP_CODE_H__

#include <stdint.h>

namespace eular {
namespace upnp {

enum UpnpCode : int32_t {
    OK                          = 0,
    CreateSocketFail            = -1,
    InvalidInternalIP           = -2,
    BindFail                    = -3,
    SetBroadcastFail            = -4,
    SetTTLFail                  = -5,
    NonBlockingFail             = -6,
    SendFail                    = -7,
    EventStartFail              = -8,
    ReceiveFail                 = -9,
    RequestFail                 = -10,
    DescriptionNotFound         = -11,
    DiscoverError               = -12,
    DescriptionError            = -13,
    GetExternalIPAddress_Error  = -14,
    GetPortMappingEntry_Error   = -15,
    DeletePortMapping_Error     = -16,
    AddPortMapping_Error        = -17,
    InvalidDescription          = -18,
    PortIsOccupied              = -19,
    UserCancel                  = -20,
    GetGenericPortMappingEntry_Error = -21,
    XMLParseError               = -22,
    InvalidXMLResponse          = -23,
    XMLNoSpecificElement        = -24,
    NotFound                    = -25,
    MappedPortInconsistent      = -26,
    HttpPostError               = -27,
    InvalidParameter            = -28,
};

} // namespace upnp
} // namespace eular

#endif // __UPNP_CODE_H__
