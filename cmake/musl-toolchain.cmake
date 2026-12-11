# musl-toolchain.cmake
# Usage:
#   cmake -S . -B build-musl -DCMAKE_TOOLCHAIN_FILE=cmake/musl-toolchain.cmake
#
# Environment overrides:
#   MUSL_PATH=/opt/musl-toolchain
#   MUSL_TRIPLE=x86_64-linux-musl

if(DEFINED ENV{MUSL_PATH})
    set(MUSL_PATH "$ENV{MUSL_PATH}" CACHE PATH "musl toolchain root")
else()
    set(MUSL_PATH "/opt/musl-toolchain" CACHE PATH "musl toolchain root")
endif()

if(DEFINED ENV{MUSL_TRIPLE})
    set(MUSL_TRIPLE "$ENV{MUSL_TRIPLE}" CACHE STRING "musl target triple")
else()
    set(MUSL_TRIPLE "x86_64-linux-musl" CACHE STRING "musl target triple")
endif()

message(STATUS "Using musl toolchain at: ${MUSL_PATH}")
message(STATUS "Using musl target triple: ${MUSL_TRIPLE}")

set(CMAKE_SYSTEM_NAME Linux)

if(MUSL_TRIPLE MATCHES "^(x86_64|amd64)")
    set(CMAKE_SYSTEM_PROCESSOR x86_64)
elseif(MUSL_TRIPLE MATCHES "^aarch64")
    set(CMAKE_SYSTEM_PROCESSOR aarch64)
elseif(MUSL_TRIPLE MATCHES "^(arm|armv)")
    set(CMAKE_SYSTEM_PROCESSOR arm)
elseif(MUSL_TRIPLE MATCHES "^(i[3-6]86|x86)")
    set(CMAKE_SYSTEM_PROCESSOR x86)
else()
    set(CMAKE_SYSTEM_PROCESSOR "${MUSL_TRIPLE}")
endif()

set(_MUSL_BIN "${MUSL_PATH}/bin")

set(CMAKE_C_COMPILER "${_MUSL_BIN}/${MUSL_TRIPLE}-gcc")
set(CMAKE_CXX_COMPILER "${_MUSL_BIN}/${MUSL_TRIPLE}-g++")
set(CMAKE_AR "${_MUSL_BIN}/${MUSL_TRIPLE}-ar" CACHE FILEPATH "")
set(CMAKE_RANLIB "${_MUSL_BIN}/${MUSL_TRIPLE}-ranlib" CACHE FILEPATH "")
set(CMAKE_STRIP "${_MUSL_BIN}/${MUSL_TRIPLE}-strip" CACHE FILEPATH "")

set(CMAKE_SYSROOT "${MUSL_PATH}/${MUSL_TRIPLE}")

set(CMAKE_FIND_ROOT_PATH "${CMAKE_SYSROOT}" CACHE PATH "musl sysroot")
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)

set(CMAKE_EXE_LINKER_FLAGS_INIT "-static")

set(UPNPEV_BUILD_STATIC ON CACHE BOOL "Build static libraries")
set(UPNPEV_BUILD_SHARED OFF CACHE BOOL "Build shared libraries")
set(UPNPEV_ENABLE_LOG OFF CACHE BOOL "Disable log2 dependency for musl builds")
set(UPNPC_BUILD_EXAMPLE ON CACHE BOOL "Build examples for musl library builds")
set(USE_UNWIND OFF CACHE BOOL "Disable libunwind stack traces for musl builds")
set(EVENT__DISABLE_OPENSSL ON CACHE BOOL "Disable OpenSSL in libevent for musl builds" FORCE)
