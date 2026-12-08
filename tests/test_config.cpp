#include "mqttw/config.hpp"
#include "mqttw/error.hpp"

#include <catch2/catch.hpp>

#include <cstdlib>
#include <string>

using mqttw::Config;
using mqttw::Error;
using mqttw::ErrorKind;
using mqttw::LastWill;
using mqttw::QoS;

namespace {

Config usable() {
    Config config;
    config.host = "broker.internal";
    config.clientId = "a-test";
    return config;
}

// What validate() complained about, or "" when it was happy.
std::string complaint(const Config& config) {
    try {
        config.validate();
    } catch (const Error& error) {
        CHECK(error.kind() == ErrorKind::Config);
        return error.what();
    }
    return std::string();
}

}  // namespace

TEST_CASE("the defaults are usable once there is a host") {
    CHECK(complaint(usable()).empty());

    Config bare;
    CHECK(complaint(bare).find("host") != std::string::npos);
}

TEST_CASE("the port follows TLS unless it is set") {
    Config config = usable();
    CHECK(config.effectivePort() == 1883);

    config.tls.enabled = true;
    config.tls.caFile = "/etc/ssl/certs/ca.pem";
    CHECK(config.effectivePort() == 8883);

    config.port = 1884;
    CHECK(config.effectivePort() == 1884);
}

TEST_CASE("a persistent session needs a client id to be remembered by") {
    Config config = usable();
    config.cleanSession = false;
    CHECK(complaint(config).empty());

    config.clientId.clear();
    CHECK(complaint(config).find("clientId") != std::string::npos);
}

TEST_CASE("a password with no username cannot be sent at all") {
    Config config = usable();
    config.password = "s3cret";
    CHECK(complaint(config).find("username") != std::string::npos);

    config.username = "sensor";
    CHECK(complaint(config).empty());
}

TEST_CASE("the settings that would wedge the reconnect loop are refused") {
    Config config = usable();

    config.keepAlive = std::chrono::seconds(2);
    CHECK(complaint(config).find("keepAlive") != std::string::npos);
    config.keepAlive = std::chrono::seconds(30);

    config.reconnectMinDelay = std::chrono::milliseconds(0);
    CHECK(complaint(config).find("reconnectMinDelay") != std::string::npos);
    config.reconnectMinDelay = std::chrono::milliseconds(1000);

    config.reconnectMaxDelay = std::chrono::milliseconds(500);
    CHECK(complaint(config).find("reconnectMaxDelay") != std::string::npos);
    config.reconnectMaxDelay = std::chrono::milliseconds(30000);

    config.connectTimeout = std::chrono::milliseconds(0);
    CHECK(complaint(config).find("connectTimeout") != std::string::npos);
}

TEST_CASE("a queue of nothing, and a payload limit of nothing, are mistakes") {
    Config config = usable();

    config.incomingQueueSize = 0;
    CHECK(complaint(config).find("incomingQueueSize") != std::string::npos);
    config.incomingQueueSize = 10;

    config.maxPayloadBytes = 0;
    CHECK(complaint(config).find("maxPayloadBytes") != std::string::npos);

    config.maxPayloadBytes = 300u * 1000u * 1000u;
    CHECK(complaint(config).find("MQTT itself") != std::string::npos);
}

TEST_CASE("a will is checked as closely as a topic") {
    Config config = usable();
    LastWill will;
    will.topic = "myapp/status";
    config.will = will;
    CHECK(complaint(config).empty());

    will.topic.clear();
    config.will = will;
    CHECK(complaint(config).find("will has no topic") != std::string::npos);

    will.topic = "myapp/+/status";
    config.will = will;
    CHECK(complaint(config).find("wildcard") != std::string::npos);
}

TEST_CASE("TLS without anything to verify against is refused, and so is the reverse") {
    Config config = usable();
    config.tls.enabled = true;
    CHECK(complaint(config).find("nothing to verify") != std::string::npos);

    config.tls.caFile = "/etc/ssl/certs/ca.pem";
    CHECK(complaint(config).empty());

    config.tls.certFile = "/etc/ssl/certs/client.pem";
    CHECK(complaint(config).find("keyFile") != std::string::npos);
    config.tls.keyFile = "/etc/ssl/private/client.key";
    CHECK(complaint(config).empty());

    // Files given but TLS off would be a connection in the clear that looks
    // encrypted in the configuration file. That is worth refusing.
    config.tls.enabled = false;
    CHECK(complaint(config).find("in the clear") != std::string::npos);
}

TEST_CASE("describe() is safe to log") {
    Config config = usable();
    config.username = "sensor";
    config.password = "s3cret";

    const std::string text = config.describe();
    CHECK(text.find("mqtt://broker.internal:1883") != std::string::npos);
    CHECK(text.find("a-test") != std::string::npos);
    CHECK(text.find("sensor") != std::string::npos);
    CHECK(text.find("s3cret") == std::string::npos);

    config.tls.enabled = true;
    config.tls.caFile = "/etc/ssl/certs/ca.pem";
    CHECK(config.describe().find("mqtts://broker.internal:8883") != std::string::npos);
}

TEST_CASE("the environment fills in what it has and leaves the rest alone") {
    setenv("MQTTW_HOST", "env-broker", 1);
    setenv("MQTTW_PORT", "1885", 1);
    setenv("MQTTW_CLIENT_ID", "from-env", 1);

    const Config config = Config::fromEnvironment();
    CHECK(config.host == "env-broker");
    CHECK(config.port == 1885);
    CHECK(config.clientId == "from-env");
    CHECK(config.qos == QoS::AtMostOnce);  // untouched

    setenv("MQTTW_PORT", "not-a-port", 1);
    CHECK_THROWS_AS(Config::fromEnvironment(), Error);

    unsetenv("MQTTW_HOST");
    unsetenv("MQTTW_PORT");
    unsetenv("MQTTW_CLIENT_ID");
}
