// mqttw - what goes wrong, and how it is reported.
//
// The rule the whole library follows: a broker that is missing, slow or has
// gone away is not an error. It is the normal state of a network, the client
// rides it out, and publish() reports it by returning false. An exception means
// the program asked for something impossible - a topic with a wildcard in it,
// a setting that cannot work, a feature libmosquitto was not built with - and
// no amount of waiting will make it work.
//
// https://github.com/elampros/app-mosquitto-mqtt-cxx

#ifndef MQTTW_ERROR_HPP
#define MQTTW_ERROR_HPP

#include <stdexcept>
#include <string>

namespace mqttw {

// Why a call failed.
enum class ErrorKind {
    Config,       // a setting is unusable: no host, port 0, an empty will topic
    Topic,        // a topic or filter that MQTT does not allow
    Payload,      // larger than Config::maxPayloadBytes, or than MQTT allows
    State,        // called on a client that was never started, or was stopped
    Credentials,  // the broker's password could not be fetched from Vault
    Unsupported,  // the MQTT library underneath cannot do this (no TLS, too old)
    Backend       // the MQTT library underneath refused, and we cannot say why
};

const char* toString(ErrorKind kind);

// Thrown by every operation in this library.
//
// The message always names the thing that was wrong - the setting, the topic -
// so that a log line is enough to find it. Payloads are never copied into it:
// they are the application's data and may be secret.
class Error : public std::runtime_error {
public:
    Error(ErrorKind kind, const std::string& message, int backendCode = 0);

    ErrorKind kind() const { return kind_; }

    // The raw return code of the MQTT library underneath, 0 when the error was
    // found before anything was handed to it. Only for logs: its meaning
    // belongs to that library and is not part of this one's interface.
    int backendCode() const { return backendCode_; }

private:
    ErrorKind kind_;
    int backendCode_;
};

}  // namespace mqttw

#endif  // MQTTW_ERROR_HPP
