include_directories(
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
    /usr/local/include
)

list(APPEND EXAMPLES
    example_mapper
    example_http
    upnpc
)

add_executable(example_mapper example_mapper.cc)

if(UPNPEV_BUILD_STATIC MATCHES "ON")
target_link_libraries(example_mapper eular::upnpev_static)
elseif(UPNPEV_BUILD_SHARED MATCHES "ON")
target_link_libraries(example_mapper eular::upnpev)
endif()

add_executable(example_http example_http.cc)

if(UPNPEV_BUILD_STATIC MATCHES "ON")
target_link_libraries(example_http eular::upnpev_static)
elseif(UPNPEV_BUILD_SHARED MATCHES "ON")
target_link_libraries(example_http eular::upnpev)
endif()

add_executable(upnpc upnpc.cc)

if(UPNPEV_BUILD_STATIC MATCHES "ON")
target_link_libraries(upnpc eular::upnpev_static)
elseif(UPNPEV_BUILD_SHARED MATCHES "ON")
target_link_libraries(upnpc eular::upnpev)
endif()

install(TARGETS upnpc
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
)

add_custom_target(examples DEPENDS ${EXAMPLES})