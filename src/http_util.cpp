/*************************************************************************
    > File Name: http_util.cpp
    > Author: hsz
    > Brief:
    > Created Time: 2025年09月11日 星期四 10时33分25秒
 ************************************************************************/

#include "http_util.h"

#include <algorithm>
#include <cctype>

#include "http_parser.h"

namespace http {
bool ParseResponseHead(const char *buffer, uint32_t size, uint32_t &statusCode, HeaderMap &headerMap, std::string *version)
{
    if (buffer == nullptr || size == 0) {
        return false;
    }

    struct Wrapper {
        explicit Wrapper(http::HeaderMap& h) : headers(h) {}
        http::HeaderMap& headers;
        std::string header_field;
    };
    Wrapper wrapper(headerMap);
    http_parser_settings settings = {};
    settings.on_header_field = [](http_parser *parser, const char *at, size_t length) -> int {
        Wrapper *wrapper = (Wrapper *)parser->data;
        wrapper->header_field.assign(at, length);
        std::transform(wrapper->header_field.begin(), wrapper->header_field.end(), wrapper->header_field.begin(), [] (unsigned char c) {
            return std::tolower(c);
        });
        return 0;
    };
    settings.on_header_value = [](http_parser *parser, const char *at, size_t length) -> int {
        Wrapper *wrapper = (Wrapper *)parser->data;
        wrapper->headers[wrapper->header_field] = std::string(at, length);
        return 0;
    };

    http_parser parser = {};
    http_parser_init(&parser, HTTP_RESPONSE);
    parser.data = &wrapper;
    size_t nparsed = http_parser_execute(&parser, &settings, buffer, size);
    if (nparsed != size) {
        return false;
    }
    statusCode = parser.status_code;
    if (version) {
        *version = "HTTP/" + std::to_string(parser.http_major) + '.' + std::to_string(parser.http_minor);
    }
    return true;
}

} // namespace http
