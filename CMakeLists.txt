cmake_minimum_required(VERSION 3.10)

project(libupnpev VERSION 1.0.0)

option(UPNPEV_BUILD_STATIC "Build shared libraries" ON)
option(UPNPEV_BUILD_SHARED "Build shared libraries" ON)
option(UPNPC_BUILD_EXAMPLE "Build sample executables" ON)
option(UPNPEV_BUILD_TESTS "Build UPnP test executables" OFF)
option(ENABLE_DEBUG "Enable debug symbol" OFF)
option(UPNPEV_ENABLE_LOG "Enable log" OFF)
option(SUBMODULE_ENABLE_INSTALL "Enable install submodule" OFF)
option(UPNPEV_SUBMODULE_ENABLE_INSTALL "Use system libevent" ON)

include(GNUInstallDirs)

if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE "RelWithDebInfo") # Release MinSizeRel RelWithDebInfo Debug
endif()

if(ENABLE_DEBUG MATCHES "ON")
    set(CMAKE_BUILD_TYPE "Debug")
endif()

# find_package(Libevent REQUIRED)
# message(STATUS "Libevent: ${Libevent_FOUND}")
# message(STATUS "  libraries: ${LIBEVENT_STATIC_LIBRARIES}")
# message(STATUS "  include path: ${LIBEVENT_INCLUDE_DIRS}")

find_package(Threads REQUIRED)

link_directories(/usr/local/lib)

set(CMAKE_POSITION_INDEPENDENT_CODE ON)

if(UPNPEV_ENABLE_LOG)
    if(NOT TARGET eular::log2_static AND NOT TARGET log2_static)
        if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/3rd/log2/CMakeLists.txt)
            add_subdirectory(3rd/log2)
        else()
            message(FATAL_ERROR "log2 submodule missing at 3rd/log2; run 'git submodule update --init --checkout 3rd/log2' or disable UPNPEV_ENABLE_LOG")
        endif()
    endif()
endif()

set(EVENT__LIBRARY_TYPE STATIC CACHE STRING "Build the bundled libevent as a static library" FORCE)
set(EVENT__DISABLE_TESTS ON CACHE BOOL "Disable libevent tests" FORCE)
set(EVENT__DISABLE_REGRESS ON CACHE BOOL "Disable libevent regress" FORCE)
set(EVENT__DISABLE_SAMPLES ON CACHE BOOL "Disable libevent samples" FORCE)
set(EVENT__DISABLE_BENCHMARK ON CACHE BOOL "Disable libevent benchmarks" FORCE)

if(NOT TARGET event_core_static AND NOT TARGET event_wrapper_static)
    if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/3rd/libevent/CMakeLists.txt)
        add_subdirectory(3rd/libevent)
    else()
        message(FATAL_ERROR "libevent submodule missing at 3rd/libevent/libevent for standalone build")
    endif()
endif()

set(INSTALL_LIB_DIR "${CMAKE_INSTALL_PREFIX}/lib" CACHE PATH "Installation directory for libraries")
set(INSTALL_INC_DIR "${CMAKE_INSTALL_PREFIX}/include/" CACHE PATH "Installation directory for headers")

file(GLOB INSTALL_HEADER    "include/upnp/*.h")
file(GLOB HEADER_LIST       "include/*.h")

file(GLOB SRC_LIST          "src/*.cpp")
list(APPEND SRC_LIST        "src/http_parser.c")

function(set_target_options target)
    if(CMAKE_CXX_COMPILER_ID STREQUAL "MSVC" OR CMAKE_CXX_SIMULATE_ID STREQUAL "MSVC")
        target_compile_definitions(${target} PRIVATE _UNICODE UNICODE NOMINMAX WIN32_LEAN_AND_MEAN)
        target_compile_options(${target} PRIVATE "/utf-8")
    elseif(CMAKE_CXX_COMPILER_ID STREQUAL "GNU" OR CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
        target_compile_definitions(${target} PRIVATE _GNU_SOURCE __USE_FILE_OFFSET64 _LARGEFILE64_SOURCE)
        target_compile_options(${target} PRIVATE -W -Wall -Werror -Wextra -Wno-deprecated -Wno-unused-variable -Wno-unused-result -Wno-unused-function -Wno-unused-parameter)
        target_link_libraries(${target} PRIVATE Threads::Threads)
    else()
        message(STATUS "Unknown compiler: ${CMAKE_CXX_COMPILER_ID}")
    endif()
endfunction()

if(UPNPEV_BUILD_STATIC)
    add_library(upnpev_static STATIC ${HEADER_LIST} ${SRC_LIST})
    add_library(eular::upnpev_static ALIAS upnpev_static)

    set_target_properties(upnpev_static PROPERTIES POSITION_INDEPENDENT_CODE ON)
    target_include_directories(upnpev_static
        PUBLIC
            $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
            $<INSTALL_INTERFACE:include>
    )

    if (UPNPEV_ENABLE_LOG)
        target_compile_definitions(upnpev_static
            PUBLIC
                UPNP_ENABLE_LOG
        )
        target_link_libraries(upnpev_static
            PUBLIC
                eular::log2_static
        )
    endif()

    set_target_options(upnpev_static)

    target_link_libraries(upnpev_static
        PUBLIC
            event_wrapper_static
    )

    target_compile_definitions(upnpev_static PRIVATE UPNPEV_STATIC)

    set_property(TARGET upnpev_static PROPERTY ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib")
    if (UPNPEV_SUBMODULE_ENABLE_INSTALL)
        install(TARGETS upnpev_static
            ARCHIVE DESTINATION "${INSTALL_LIB_DIR}"
            LIBRARY DESTINATION "${INSTALL_LIB_DIR}"
        )
    endif()
endif()

if(UPNPEV_BUILD_SHARED)
    add_library(upnpev SHARED ${HEADER_LIST} ${SRC_LIST})
    add_library(eular::upnpev ALIAS upnpev)

    target_include_directories(upnpev
        PUBLIC
            $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
            $<INSTALL_INTERFACE:include>
    )

    if (UPNPEV_ENABLE_LOG)
        target_compile_definitions(upnpev
            PUBLIC
                UPNP_ENABLE_LOG
        )
        target_link_libraries(upnpev
            PUBLIC
                eular::log2_static
        )
    endif()

    set_target_options(upnpev)

    target_link_libraries(upnpev
        PUBLIC
            event_wrapper_static
    )

    target_compile_options(upnpev PRIVATE -DUPNPEV_EXPORTS)

    if (CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
        set_target_properties (
            upnpev
            PROPERTIES
            LINK_FLAGS "-Wl,-z,now,-z,relro"
        )
    endif()

    set_property(TARGET upnpev PROPERTY LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib")
    if (UPNPEV_SUBMODULE_ENABLE_INSTALL)
        install(TARGETS upnpev
            ARCHIVE DESTINATION "${INSTALL_LIB_DIR}"
            LIBRARY DESTINATION "${INSTALL_LIB_DIR}"
        )
    endif()
endif()

if (UPNPC_BUILD_EXAMPLE)
    add_subdirectory(examples)
endif()

if(UPNPEV_BUILD_TESTS)
    add_subdirectory(test)
endif()

if (UPNPEV_SUBMODULE_ENABLE_INSTALL)
    install(FILES ${INSTALL_HEADER} DESTINATION "${INSTALL_INC_DIR}/upnp")

    # uninstall target
    if(NOT TARGET uninstall)
        configure_file(
            "${CMAKE_CURRENT_SOURCE_DIR}/cmake/uninstall.cmake.in"
            "${CMAKE_CURRENT_BINARY_DIR}/uninstall.cmake"
            IMMEDIATE @ONLY)

        add_custom_target(uninstall COMMAND ${CMAKE_COMMAND} -P ${CMAKE_CURRENT_BINARY_DIR}/uninstall.cmake)
    endif()
endif()
