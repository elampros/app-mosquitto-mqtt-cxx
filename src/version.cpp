#include "mqttw/version.hpp"

namespace mqttw {

namespace {
// Built from the macros rather than written out again, so that there is still
// only one place to change the number.
#define MQTTW_STRINGIFY_(x) #x
#define MQTTW_STRINGIFY(x) MQTTW_STRINGIFY_(x)
const char kVersion[] = MQTTW_STRINGIFY(MQTTW_VERSION_MAJOR) "." MQTTW_STRINGIFY(
    MQTTW_VERSION_MINOR) "." MQTTW_STRINGIFY(MQTTW_VERSION_PATCH);
#undef MQTTW_STRINGIFY
#undef MQTTW_STRINGIFY_
}  // namespace

const char* version() { return kVersion; }

int versionNumber() { return MQTTW_VERSION_NUMBER; }

// backendVersion() is in src/mosquitto/, because it is the only one of the
// three that depends on which MQTT library this was built with.

}  // namespace mqttw
