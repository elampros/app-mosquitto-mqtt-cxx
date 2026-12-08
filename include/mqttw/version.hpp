// mqttw - the version of the library.
//
// The numbers live here and not in CMake, so that the header a program compiles
// against and the version CMake reports can never drift apart: CMakeLists.txt
// reads them out of this file and fails the configure step if they disagree
// with project().
//
// https://github.com/elampros/app-mosquitto-mqtt-cxx

#ifndef MQTTW_VERSION_HPP
#define MQTTW_VERSION_HPP

#define MQTTW_VERSION_MAJOR 0
#define MQTTW_VERSION_MINOR 1
#define MQTTW_VERSION_PATCH 0

// 1002003 for 1.2.3, so that one comparison answers "new enough?".
#define MQTTW_VERSION_NUMBER \
    (MQTTW_VERSION_MAJOR * 1000000 + MQTTW_VERSION_MINOR * 1000 + MQTTW_VERSION_PATCH)

namespace mqttw {

// "0.1.0".
const char* version();

// The same as MQTTW_VERSION_NUMBER, but of the library that is linked in rather
// than of the header that was compiled against. They differ when a program is
// built against one version and run against another.
int versionNumber();

// The MQTT client library underneath, as "libmosquitto/2.0.18". For logs and
// for the line a program prints when asked what it is made of.
const char* backendVersion();

}  // namespace mqttw

#endif  // MQTTW_VERSION_HPP
