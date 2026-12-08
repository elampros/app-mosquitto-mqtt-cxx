// mqttw - messages, quality of service and handlers.
//
// https://github.com/elampros/app-mosquitto-mqtt-cxx

#ifndef MQTTW_TYPES_HPP
#define MQTTW_TYPES_HPP

#include "mqttw/compat.hpp"

#include <cstdint>
#include <functional>
#include <string>

namespace mqttw {

// How hard the broker tries to deliver a message.
enum class QoS : int {
    AtMostOnce = 0,   // fire and forget; may be lost
    AtLeastOnce = 1,  // acknowledged; may arrive twice
    ExactlyOnce = 2   // four-way handshake; arrives once
};

// The number MQTT puts on the wire: 0, 1 or 2.
inline int toInt(QoS qos) { return static_cast<int>(qos); }

// Throws Error(ErrorKind::Config) for anything other than 0, 1 or 2. For
// reading a QoS out of a configuration file or a command line.
QoS qosFromInt(int value);

const char* toString(QoS qos);

// A message that arrived.
struct Message {
    std::string topic;    // where it was published; never a filter, never a wildcard
    std::string payload;  // the bytes as they came, text or not
    QoS qos;              // the QoS it was actually delivered with
    bool retained;        // true when the broker had kept it from before we subscribed

    Message() : qos(QoS::AtMostOnce), retained(false) {}
};

// What to change for one message. Anything left unset uses the Config default,
// so a program that is happy with those never mentions it.
struct PublishOptions {
    Optional<QoS> qos;
    Optional<bool> retain;

    PublishOptions() {}

    static PublishOptions withQos(QoS qos) {
        PublishOptions options;
        options.qos = qos;
        return options;
    }

    // Ask the broker to keep this message and give it to everyone who
    // subscribes later. Publishing an empty retained payload is how a retained
    // message is deleted.
    static PublishOptions retained(bool retain = true) {
        PublishOptions options;
        options.retain = retain;
        return options;
    }
};

// Called for each message of a subscription.
//
// It runs on the client's own dispatcher thread, one message at a time, in the
// order they arrived - never on the thread that reads the socket, so a slow
// handler cannot stall the protocol or make the broker drop the connection. It
// still holds up the messages behind it, so work that takes long belongs on a
// queue of the application's own.
//
// An exception out of a handler is caught, logged and counted in
// Stats::handlerErrors. It never reaches the socket and never ends the client.
typedef std::function<void(const Message&)> MessageHandler;

// What subscribe() returns and unsubscribe() takes.
typedef std::uint64_t SubscriptionId;

}  // namespace mqttw

#endif  // MQTTW_TYPES_HPP
