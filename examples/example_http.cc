/*************************************************************************
    > File Name: test_http.cc
    > Author: hsz
    > Brief:
    > Created Time: 2025年09月11日 星期四 14时54分40秒
 ************************************************************************/

#include <iostream>
#include "http_client.h"
#include <event/loop.h>

int main(int argc, char **argv)
{
    ev::EventLoop loop;
    http::AsyncClient client(loop.loop());
    client.get("http://example.com", 
        [](int code, const std::string& response) {
            std::cout << "Response: " << code << " - " << response << std::endl;
        },
        [](const std::string& error) {
            std::cerr << "Error: " << error << std::endl;
        }
    );

    client.post("http://192.0.2.1:12345/upnp/control", "hello world",
        [](int code, const std::string& response) {
            std::cout << "Response: " << code << " - " << response << std::endl;
        },
        [](const std::string& error) {
            std::cerr << "Error: " << error << std::endl;
        }
    );

    loop.dispatch();
    return 0;
}
