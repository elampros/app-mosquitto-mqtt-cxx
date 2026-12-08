// mqttw - JSON payloads.
//
// Most of what goes over MQTT in an application is JSON, and writing
// `value.toText()` at every publish and parsing by hand at every handler is
// three lines of boilerplate per topic with one mistake waiting in each: a
// payload that is not JSON, arriving from something else on the broker, throws
// out of a handler and is only visible as a number in Stats.
//
//   mqttw::publishJson(*client, "stock/42", reading);
//
//   client->subscribe("stock/+", mqttw::jsonHandler(
//       [](const mqttw::Message& message, const jsonw::JsonValue& json) {
//           store(message.topic, json.getInt("count"));
//       }));
//
// jsonw is https://github.com/elampros/jsonw, a header-only C++11 wrapper over
// json-c. It is in this interface rather than behind it because a JSON payload
// is the application's data: it has to be handed over in a type the
// application can read, and inventing a second one to wrap this one would help
// nobody.
//
// https://github.com/elampros/app-mosquitto-mqtt-cxx

#ifndef MQTTW_JSON_HPP
#define MQTTW_JSON_HPP

#include "mqttw/client.hpp"

#include "jsonw/json_value.hpp"

#include <functional>
#include <string>

namespace mqttw {

// Publish `value` as its compact text. Returns what publish() returns, and
// throws what publish() throws.
bool publishJson(Publisher& publisher, const std::string& topic,
                 const jsonw::JsonValue& value,
                 const PublishOptions& options = PublishOptions());

// The same, laid out over several lines. For a topic a person reads with
// `mosquitto_sub`, and for nothing that is published often.
bool publishPrettyJson(Publisher& publisher, const std::string& topic,
                       const jsonw::JsonValue& value,
                       const PublishOptions& options = PublishOptions());

// The payload of `message` as JSON.
//
// Throws Error(ErrorKind::Payload), naming the topic and what json-c made of
// it, when it is not JSON. The payload itself is not in the message: it is the
// application's data and may be anything.
jsonw::JsonValue parseJson(const Message& message);

// What jsonHandler() hands the message to.
typedef std::function<void(const Message& message, const jsonw::JsonValue& json)>
    JsonMessageHandler;

// Turns a handler that wants JSON into one that subscribe() takes.
//
// A payload that is not JSON does not reach `handler`. It goes to
// `onBadPayload` if one is given - which is the place to count it, log the
// topic, or publish it somewhere for a person to look at. With no
// `onBadPayload` the Error is left to come out of the handler, where the client
// catches it, writes it to the log sink and counts it in Stats::handlerErrors:
// never silent, and never fatal.
MessageHandler jsonHandler(const JsonMessageHandler& handler,
                           const MessageHandler& onBadPayload = MessageHandler());

}  // namespace mqttw

#endif  // MQTTW_JSON_HPP
