# mqttw - MQTT for C++11 applications that never see the MQTT library.
#
# Minimum 3.16 because app-vault-cxx asks for it, and it is not optional here.
# jsonw and appconfig are happy with 3.5, so without Vault this would say 3.5
# like they do. CentOS 7: the cmake3 package of EPEL is 3.17 and is enough; the
# stock "cmake" is 2.8.12 and is far too old.
cmake_minimum_required(VERSION 3.16)

# The version lives in include/mqttw/version.hpp and is read out of it, so that
# the header a program compiles against and the version CMake reports can never
# drift apart. Two sources of truth would be one too many, so this fails the
# configure step rather than shipping a mislabelled tag.
file(READ "${CMAKE_CURRENT_LIST_DIR}/include/mqttw/version.hpp" _mqttw_version_header)
foreach(_part MAJOR MINOR PATCH)
    string(REGEX MATCH "define MQTTW_VERSION_${_part} ([0-9]+)"
           _matched "${_mqttw_version_header}")
    if(NOT _matched)
        message(FATAL_ERROR
                "cannot find MQTTW_VERSION_${_part} in include/mqttw/version.hpp")
    endif()
    set(_mqttw_version_${_part} "${CMAKE_MATCH_1}")
endforeach()
unset(_mqttw_version_header)

project(mqttw
        VERSION "${_mqttw_version_MAJOR}.${_mqttw_version_MINOR}.${_mqttw_version_PATCH}"
        LANGUAGES CXX)

message(STATUS "mqttw: version ${PROJECT_VERSION}")

# C++11 on purpose, with extensions off so that GNU-only syntax cannot creep in
# unnoticed: this has to build with the stock compiler of CentOS 7, gcc 4.8.5.
set(CMAKE_CXX_STANDARD 11)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Debug CACHE STRING "" FORCE)
endif()

set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

option(MQTTW_BUILD_TESTS    "Build the test suite"              ON)
option(MQTTW_BUILD_EXAMPLES "Build the example programs"        ON)
option(MQTTW_WERROR         "Turn compiler warnings into errors" OFF)
option(MQTTW_INTEGRATION_TESTS
       "Register the integration tests with CTest (needs a live broker)" OFF)

# ---------------------------------------------------------------------------
# libmosquitto
#
# It has no CMake package and, before 1.6, no pkg-config file either, so look
# for the header and the library by hand. CentOS 7: yum install mosquitto-devel
# from EPEL. Debian/Ubuntu: apt install libmosquitto-dev.
# ---------------------------------------------------------------------------

set(MQTTW_MOSQUITTO_ROOT "" CACHE PATH
    "Directory holding include/mosquitto.h and lib/libmosquitto, if it is not a
     place the compiler already looks")

find_path(MOSQUITTO_INCLUDE_DIR mosquitto.h
          HINTS "${MQTTW_MOSQUITTO_ROOT}/include")
find_library(MOSQUITTO_LIBRARY NAMES mosquitto
             HINTS "${MQTTW_MOSQUITTO_ROOT}/lib" "${MQTTW_MOSQUITTO_ROOT}/lib64")

if(NOT MOSQUITTO_INCLUDE_DIR OR NOT MOSQUITTO_LIBRARY)
    message(FATAL_ERROR
        "libmosquitto was not found.\n"
        "  CentOS 7 / RHEL : sudo yum install epel-release && sudo yum install mosquitto-devel\n"
        "  Debian / Ubuntu : sudo apt install libmosquitto-dev\n"
        "or point CMake at a build of it with -DMQTTW_MOSQUITTO_ROOT=/path/to/mosquitto")
endif()

# Which version it is decides which features the backend compiles in, so say so
# at configure time rather than leaving it to be discovered in a #if.
file(READ "${MOSQUITTO_INCLUDE_DIR}/mosquitto.h" _mosq_header)
foreach(_part MAJOR MINOR REVISION)
    string(REGEX MATCH "define LIBMOSQUITTO_${_part} ([0-9]+)" _matched "${_mosq_header}")
    set(_mosq_${_part} "${CMAKE_MATCH_1}")
endforeach()
unset(_mosq_header)
set(MQTTW_MOSQUITTO_VERSION "${_mosq_MAJOR}.${_mosq_MINOR}.${_mosq_REVISION}")

if(_mosq_MAJOR LESS 2 AND _mosq_MINOR LESS 4)
    message(FATAL_ERROR
        "libmosquitto ${MQTTW_MOSQUITTO_VERSION} is too old; mqttw needs 1.4 or newer")
endif()


# ---------------------------------------------------------------------------
# the rest of the family
#
# jsonw, appconfig and app-vault-cxx are required, not optional. The settings a
# program hands this library come out of a JSON configuration file, that file is
# described and checked by appconfig, appconfig reads it with jsonw, and the
# broker's password may be in Vault rather than in the file. Making any of them
# optional would mean two versions of the settings interface, one of them
# untested.
#
# Where they come from, in this order:
#
#   1. the enclosing project already added them, so the targets are there
#   2. -DMQTTW_JSONW_DIR=... / -DMQTTW_APPCONFIG_DIR=... / -DMQTTW_VAULT_DIR=...
#   3. external/jsonw, external/appconfig, external/vault - the submodules,
#      which is the usual case:
#        git clone --recurse-submodules https://github.com/elampros/app-mosquitto-mqtt-cxx
#        git submodule update --init            (in a clone that already exists)
#   4. a checkout next to this one
#
# jsonw is added before appconfig on purpose: appconfig looks for the target
# first, so this way there is one copy of jsonw in the build and not two.
# ---------------------------------------------------------------------------

set(MQTTW_JSONW_DIR     "" CACHE PATH "Directory holding jsonw, if it is neither external/jsonw nor a sibling")
set(MQTTW_APPCONFIG_DIR "" CACHE PATH "Directory holding app-config-cxx, if it is neither external/appconfig nor a sibling")
set(MQTTW_VAULT_DIR     "" CACHE PATH "Directory holding app-vault-cxx, if it is neither external/vault nor a sibling")

function(_mqttw_locate out_var given external_name sibling_name what)
    if(given)
        set(${out_var} "${given}" PARENT_SCOPE)
        return()
    endif()
    foreach(_candidate
            "${CMAKE_CURRENT_SOURCE_DIR}/external/${external_name}"
            "${CMAKE_CURRENT_SOURCE_DIR}/../${sibling_name}")
        if(EXISTS "${_candidate}/CMakeLists.txt")
            set(${out_var} "${_candidate}" PARENT_SCOPE)
            return()
        endif()
    endforeach()
    message(FATAL_ERROR
        "${what} was not found, and mqttw cannot be built without it.\n"
        "  git submodule update --init\n"
        "or point CMake at a checkout of it with -DMQTTW_${out_var}=/path/to/${sibling_name}")
endfunction()

# Their own tests and examples are their business, not ours. FORCE because they
# declare them with option(), and with CMP0077 unset option() would write over
# a plain variable.
set(JSONW_BUILD_TESTS       OFF CACHE BOOL "" FORCE)
set(JSONW_BUILD_EXAMPLES    OFF CACHE BOOL "" FORCE)
set(APPCONFIG_BUILD_TESTS   OFF CACHE BOOL "" FORCE)
set(APPCONFIG_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(VAULT_BUILD_TESTS       OFF CACHE BOOL "" FORCE)
set(VAULT_BUILD_EXAMPLES    OFF CACHE BOOL "" FORCE)

# app-vault-cxx can speak HTTP through libcurl or through cpp-httplib, and
# fetches cpp-httplib from the network when it is asked for and not installed.
# libcurl is on every machine this library targets, so that is the default here
# and nothing is fetched. Pass -DVAULT_WITH_HTTPLIB=ON to choose otherwise.
if(NOT DEFINED VAULT_WITH_CURL)
    set(VAULT_WITH_CURL ON CACHE BOOL "" FORCE)
endif()
if(NOT DEFINED VAULT_WITH_HTTPLIB)
    set(VAULT_WITH_HTTPLIB OFF CACHE BOOL "" FORCE)
endif()

if(NOT TARGET jsonw)
    _mqttw_locate(JSONW_DIR "${MQTTW_JSONW_DIR}" jsonw jsonw "jsonw")
    message(STATUS "mqttw: jsonw from ${JSONW_DIR}")
    add_subdirectory("${JSONW_DIR}" "${CMAKE_CURRENT_BINARY_DIR}/jsonw")
endif()

if(NOT TARGET appconfig)
    _mqttw_locate(APPCONFIG_DIR "${MQTTW_APPCONFIG_DIR}" appconfig app-config-cxx "app-config-cxx")
    message(STATUS "mqttw: appconfig from ${APPCONFIG_DIR}")
    add_subdirectory("${APPCONFIG_DIR}" "${CMAKE_CURRENT_BINARY_DIR}/appconfig")
endif()

if(NOT TARGET vault)
    _mqttw_locate(VAULT_DIR "${MQTTW_VAULT_DIR}" vault app-vault-cxx "app-vault-cxx")
    message(STATUS "mqttw: app-vault-cxx from ${VAULT_DIR}")
    add_subdirectory("${VAULT_DIR}" "${CMAKE_CURRENT_BINARY_DIR}/vault")
endif()

# ---------------------------------------------------------------------------
# the library
#
# Everything above the backend is plain C++ with no MQTT library in it. The two
# files under src/mosquitto are the only ones that include mosquitto.h, and
# libmosquitto is linked PRIVATE so that it does not reach a consumer's include
# path or link line: an application that uses mqttw does not link libmosquitto
# and cannot call it.
# ---------------------------------------------------------------------------

add_library(mqttw
    src/version.cpp
    src/error.cpp
    src/types.cpp
    src/topic.cpp
    src/config.cpp
    src/client_base.cpp
    src/json.cpp
    src/settings.cpp
    src/vault_credentials.cpp
    src/mosquitto/library_guard.cpp
    src/mosquitto/mosquitto_backend.cpp)

target_include_directories(mqttw
    PUBLIC  $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
            $<INSTALL_INTERFACE:include>
    PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)

target_include_directories(mqttw SYSTEM PRIVATE ${MOSQUITTO_INCLUDE_DIR})

# libmosquitto and app-vault-cxx are PRIVATE: neither appears in a header this
# library installs, so neither reaches a consumer's include path or link line.
# An application that uses mqttw cannot call either of them, which is the point
# - the MQTT library is hidden because it is replaceable, and the Vault client
# is hidden because whether Vault is used at all is a line in a configuration
# file and not something the program should have to know about.
target_link_libraries(mqttw PRIVATE ${MOSQUITTO_LIBRARY} vault)

# jsonw and appconfig are PUBLIC, because they are in the interface on purpose:
# mqttw::Settings describes itself to an appconfig::Binder, so that it can be a
# section of the application's own settings class, and mqttw/json.hpp hands out
# jsonw::JsonValue.
target_link_libraries(mqttw PUBLIC jsonw appconfig)

find_package(Threads REQUIRED)
target_link_libraries(mqttw PUBLIC Threads::Threads)

if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(mqttw PRIVATE
        -Wall -Wextra -Wpedantic -Wshadow -Wconversion -Wsign-conversion)
    if(MQTTW_WERROR)
        target_compile_options(mqttw PRIVATE -Werror)
    endif()
endif()

set_target_properties(mqttw PROPERTIES
    VERSION   ${PROJECT_VERSION}
    SOVERSION ${PROJECT_VERSION_MAJOR})

add_library(mqttw::mqttw ALIAS mqttw)

# ---------------------------------------------------------------------------
# installing
# ---------------------------------------------------------------------------

include(GNUInstallDirs)

# The library and its headers, and no CMake package: an exported target would
# have to name jsonw, appconfig and vault as its dependencies, and those are
# header-only or built here rather than installed, so the export would point at
# targets the consumer does not have. add_subdirectory() is the supported way
# to use this library from another CMake project, and it is what the README
# says. Making find_package(mqttw) work means installing all four, which is on
# the list.
install(TARGETS mqttw
        LIBRARY  DESTINATION ${CMAKE_INSTALL_LIBDIR}
        ARCHIVE  DESTINATION ${CMAKE_INSTALL_LIBDIR}
        RUNTIME  DESTINATION ${CMAKE_INSTALL_BINDIR})
install(DIRECTORY include/mqttw DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})

# ---------------------------------------------------------------------------
# subdirectories
# ---------------------------------------------------------------------------

if(MQTTW_BUILD_EXAMPLES)
    add_subdirectory(examples)
endif()

if(MQTTW_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()

message(STATUS "")
message(STATUS "mqttw ${PROJECT_VERSION}")
message(STATUS "  C++ standard      : ${CMAKE_CXX_STANDARD}")
message(STATUS "  libmosquitto      : ${MQTTW_MOSQUITTO_VERSION} (${MOSQUITTO_LIBRARY})")
message(STATUS "  vault HTTP backend: curl=${VAULT_WITH_CURL} httplib=${VAULT_WITH_HTTPLIB}")
message(STATUS "  examples / tests  : ${MQTTW_BUILD_EXAMPLES} / ${MQTTW_BUILD_TESTS}")
message(STATUS "  integration tests : ${MQTTW_INTEGRATION_TESTS}")
message(STATUS "")
