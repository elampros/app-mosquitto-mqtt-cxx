# mqttw - MQTT for C++11 applications that never see the MQTT library.
#
# Minimum 3.5 for the same reason as jsonw and appconfig: it is the oldest
# version CMake 4.x still accepts, and it works with the cmake3 package on
# CentOS 7. The stock CentOS 7 "cmake" is 2.8.12 and is too old - use cmake3.
cmake_minimum_required(VERSION 3.5)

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
    src/mosquitto/library_guard.cpp
    src/mosquitto/mosquitto_backend.cpp)

target_include_directories(mqttw
    PUBLIC  $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
            $<INSTALL_INTERFACE:include>
    PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)

target_include_directories(mqttw SYSTEM PRIVATE ${MOSQUITTO_INCLUDE_DIR})
target_link_libraries(mqttw PRIVATE ${MOSQUITTO_LIBRARY})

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

install(TARGETS mqttw
        EXPORT mqttwTargets
        LIBRARY  DESTINATION ${CMAKE_INSTALL_LIBDIR}
        ARCHIVE  DESTINATION ${CMAKE_INSTALL_LIBDIR}
        RUNTIME  DESTINATION ${CMAKE_INSTALL_BINDIR}
        INCLUDES DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})
install(DIRECTORY include/mqttw DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})
install(EXPORT mqttwTargets
        FILE mqttwTargets.cmake
        NAMESPACE mqttw::
        DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/mqttw)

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
message(STATUS "  examples / tests  : ${MQTTW_BUILD_EXAMPLES} / ${MQTTW_BUILD_TESTS}")
message(STATUS "  integration tests : ${MQTTW_INTEGRATION_TESTS}")
message(STATUS "")
