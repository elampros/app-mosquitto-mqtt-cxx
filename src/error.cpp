#include "mqttw/error.hpp"

namespace mqttw {

const char* toString(ErrorKind kind) {
    switch (kind) {
        case ErrorKind::Config:      return "configuration";
        case ErrorKind::Topic:       return "topic";
        case ErrorKind::Payload:     return "payload";
        case ErrorKind::State:       return "state";
        case ErrorKind::Credentials: return "credentials";
        case ErrorKind::Unsupported: return "unsupported";
        case ErrorKind::Backend:     return "backend";
    }
    return "unknown";
}

Error::Error(ErrorKind kind, const std::string& message, int backendCode)
    : std::runtime_error(message), kind_(kind), backendCode_(backendCode) {}

}  // namespace mqttw
