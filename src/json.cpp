#include "mqttw/json.hpp"

#include "mqttw/error.hpp"

namespace mqttw {

bool publishJson(Publisher& publisher, const std::string& topic,
                 const jsonw::JsonValue& value, const PublishOptions& options) {
    return publisher.publish(topic, value.toText(), options);
}

bool publishPrettyJson(Publisher& publisher, const std::string& topic,
                       const jsonw::JsonValue& value, const PublishOptions& options) {
    return publisher.publish(topic, value.toPrettyText(), options);
}

jsonw::JsonValue parseJson(const Message& message) {
    try {
        return jsonw::JsonValue::parseFromText(message.payload);
    } catch (const jsonw::JsonError& error) {
        // json-c's own description of the problem, which names the kind of
        // syntax error and not the text it found it in.
        throw Error(ErrorKind::Payload, "the payload of \"" + message.topic +
                                            "\" is not JSON: " + error.what());
    }
}

MessageHandler jsonHandler(const JsonMessageHandler& handler,
                           const MessageHandler& onBadPayload) {
    if (!handler) {
        throw Error(ErrorKind::Config, "jsonHandler() was given no handler");
    }

    return [handler, onBadPayload](const Message& message) {
        jsonw::JsonValue json = jsonw::JsonValue::createEmptyObject();
        try {
            json = parseJson(message);
        } catch (const Error&) {
            if (!onBadPayload) throw;
            onBadPayload(message);
            return;
        }
        handler(message, json);
    };
}

}  // namespace mqttw
