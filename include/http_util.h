/*************************************************************************
    > File Name: http_util.h
    > Author: hsz
    > Brief:
    > Created Time: 2025年09月11日 星期四 10时33分22秒
 ************************************************************************/

#ifndef __UPNP_HTTP_UTIL_H__
#define __UPNP_HTTP_UTIL_H__

#include <ctype.h>
#include <stdint.h>

#include <string>
#include <map>

namespace http {

using HeaderMap = std::map<std::string, std::string>;

bool ParseResponseHead(const char *buffer, uint32_t size, uint32_t &statusCode, HeaderMap &headerMap, std::string *version = nullptr);

} // namespace http

#endif // __UPNP_HTTP_UTIL_H__
