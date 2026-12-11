file(GLOB TEST_SRC_LIST ${CMAKE_CURRENT_SOURCE_DIR}/*.cc)

add_executable(upnpev_tests ${TEST_SRC_LIST})
target_include_directories(upnpev_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})

if(UPNPEV_BUILD_STATIC MATCHES "ON")
    target_link_libraries(upnpev_tests PRIVATE eular::upnpev_static)
elseif(UPNPEV_BUILD_SHARED MATCHES "ON")
    target_link_libraries(upnpev_tests PRIVATE eular::upnpev)
endif()

set_target_options(upnpev_tests)

add_custom_target(test_upnpev COMMAND upnpev_tests DEPENDS upnpev_tests)
