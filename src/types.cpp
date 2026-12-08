#include "mqttw/types.hpp"

#include "mqttw/client.hpp"
#include "mqttw/error.hpp"

#include <sstream>

namespace mqttw {

QoS qosFromInt(int value) {
    switch (value) {
        case 0: return QoS::AtMostOnce;
        case 1: return QoS::AtLeastOnce;
        case 2: return QoS::ExactlyOnce;
        default: break;
    }
    std::ostringstream message;
    message << "a QoS has to be 0, 1 or 2, but it is " << value;
    throw Error(ErrorKind::Config, message.str());
}

const char* toString(QoS qos) {
    switch (qos) {
        case QoS::AtMostOnce:  return "at most once (0)";
        case QoS::AtLeastOnce: return "at least once (1)";
        case QoS::ExactlyOnce: return "exactly once (2)";
    }
    return "unknown";
}

const char* toString(LogLevel level) {
    switch (level) {
        case LogLevel::Error:   return "error";
        case LogLevel::Warning: return "warning";
        case LogLevel::Info:    return "info";
        case LogLevel::Debug:   return "debug";
    }
    return "unknown";
}

}  // namespace mqttw
