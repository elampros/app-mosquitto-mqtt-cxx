#include "mqttw/config.hpp"

#include "mqttw/error.hpp"
#include "mqttw/topic.hpp"

#include <cstdlib>
#include <sstream>
#include <string>

namespace mqttw {
namespace {

// The largest payload MQTT can describe: its remaining-length field is four
// bytes of seven bits each. No broker allows anything close to it.
const std::size_t kMqttPayloadCeiling = 268435455;

// mosquitto refuses a keep-alive below this, and so do most brokers.
const long kMinKeepAliveSeconds = 5;

void fail(const std::string& message) { throw Error(ErrorKind::Config, message); }

const char* environmentValue(const char* name) {
    const char* value = std::getenv(name);
    return (value && *value) ? value : 0;
}

bool isTruthy(const std::string& text) {
    return text == "1" || text == "true" || text == "TRUE" || text == "yes" ||
           text == "YES" || text == "on" || text == "ON";
}

}  // namespace

std::uint16_t Config::effectivePort() const {
    if (port != 0) return port;
    return tls.enabled ? static_cast<std::uint16_t>(8883) : static_cast<std::uint16_t>(1883);
}

void Config::validate() const {
    if (host.empty()) {
        fail("no broker host: set Config::host to the name or address of the broker");
    }

    if (!cleanSession && clientId.empty()) {
        fail("cleanSession is off, which asks the broker to remember this client "
             "between runs, but there is no clientId for it to remember it by");
    }

    if (!password.empty() && username.empty()) {
        fail("a password was given without a username; MQTT has no way to send one "
             "on its own");
    }

    if (keepAlive.count() < kMinKeepAliveSeconds) {
        std::ostringstream message;
        message << "keepAlive is " << keepAlive.count()
                << " seconds; brokers refuse anything below " << kMinKeepAliveSeconds;
        fail(message.str());
    }

    if (reconnectMinDelay.count() <= 0) {
        fail("reconnectMinDelay has to be at least one millisecond, or a broker that "
             "is down would be retried in a tight loop");
    }
    if (reconnectMaxDelay < reconnectMinDelay) {
        std::ostringstream message;
        message << "reconnectMaxDelay (" << reconnectMaxDelay.count()
                << " ms) is below reconnectMinDelay (" << reconnectMinDelay.count()
                << " ms)";
        fail(message.str());
    }

    if (connectTimeout.count() <= 0) {
        fail("connectTimeout has to be at least one millisecond; it is what stops a "
             "connection attempt that will never be answered from wedging the "
             "reconnect loop");
    }

    if (incomingQueueSize == 0) {
        fail("incomingQueueSize is 0, so every message that arrived would be dropped "
             "before its handler saw it");
    }

    if (maxPayloadBytes == 0) {
        fail("maxPayloadBytes is 0, so nothing could be published");
    }
    if (maxPayloadBytes > kMqttPayloadCeiling) {
        std::ostringstream message;
        message << "maxPayloadBytes is " << maxPayloadBytes << "; MQTT itself cannot "
                << "carry more than " << kMqttPayloadCeiling << " bytes";
        fail(message.str());
    }

    if (will.hasValue()) {
        const LastWill& lastWill = will.value();
        if (lastWill.topic.empty()) {
            fail("the will has no topic: set LastWill::topic, or leave Config::will "
                 "empty to have no status topic at all");
        }
        std::string reason;
        if (!topic::isValidName(lastWill.topic, &reason)) {
            fail("the will topic \"" + lastWill.topic + "\" cannot be used: " + reason);
        }
        if (lastWill.payload.size() > maxPayloadBytes) {
            fail("the will payload is larger than maxPayloadBytes");
        }
    }

    if (tls.enabled) {
        if (tls.caFile.empty() && tls.caPath.empty() && !tls.useSystemCaStore) {
            fail("TLS is on but there is nothing to verify the broker against: set "
                 "TlsOptions::caFile, caPath, or useSystemCaStore");
        }
        if (tls.certFile.empty() != tls.keyFile.empty()) {
            fail("a client certificate needs both TlsOptions::certFile and keyFile; "
                 "only one of them was given");
        }
        if (!tls.verifyPeer && (!tls.caFile.empty() || !tls.caPath.empty())) {
            // Not fatal, but worth saying: it is almost always a mistake left
            // over from debugging.
        }
    } else {
        if (!tls.caFile.empty() || !tls.caPath.empty() || !tls.certFile.empty()) {
            fail("TLS files were given but TlsOptions::enabled is false, so the "
                 "connection would be in the clear; set enabled to true");
        }
    }
}

std::string Config::describe() const {
    std::ostringstream text;
    text << (tls.enabled ? "mqtts://" : "mqtt://") << host << ":" << effectivePort();
    if (clientId.empty()) {
        text << " with a client id of the broker's choosing";
    } else {
        text << " as " << clientId;
    }
    if (!username.empty()) text << ", user " << username;
    if (!cleanSession) text << ", persistent session";
    return text.str();
}

Config Config::fromEnvironment() {
    Config config;

    if (const char* value = environmentValue("MQTTW_HOST")) config.host = value;
    if (const char* value = environmentValue("MQTTW_CLIENT_ID")) config.clientId = value;
    if (const char* value = environmentValue("MQTTW_USERNAME")) config.username = value;
    if (const char* value = environmentValue("MQTTW_PASSWORD")) config.password = value;

    if (const char* value = environmentValue("MQTTW_PORT")) {
        char* end = 0;
        const long parsed = std::strtol(value, &end, 10);
        if (end == value || *end != '\0' || parsed < 1 || parsed > 65535) {
            throw Error(ErrorKind::Config, std::string("MQTTW_PORT is \"") + value +
                                               "\", which is not a port number");
        }
        config.port = static_cast<std::uint16_t>(parsed);
    }

    if (const char* value = environmentValue("MQTTW_TLS")) {
        config.tls.enabled = isTruthy(value);
    }
    if (const char* value = environmentValue("MQTTW_TLS_CAFILE")) {
        config.tls.caFile = value;
        config.tls.enabled = true;
    }

    return config;
}

}  // namespace mqttw
