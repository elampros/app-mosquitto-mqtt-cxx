#include "mqttw/client.hpp"
#include "mqttw/compat.hpp"
#include "mqttw/error.hpp"
#include "mqttw/types.hpp"
#include "mqttw/version.hpp"

#include <catch2/catch.hpp>

#include <string>

using mqttw::Error;
using mqttw::ErrorKind;
using mqttw::Optional;
using mqttw::QoS;

TEST_CASE("the version in the header and the version in the library agree") {
    CHECK(std::string(mqttw::version()) == "0.1.0");
    CHECK(mqttw::versionNumber() == MQTTW_VERSION_NUMBER);
    CHECK(std::string(mqttw::backendVersion()).find("libmosquitto/") == 0);
}

TEST_CASE("an Error carries what went wrong as well as a sentence about it") {
    const Error error(ErrorKind::Payload, "too big", 7);
    CHECK(error.kind() == ErrorKind::Payload);
    CHECK(error.backendCode() == 7);
    CHECK(std::string(error.what()) == "too big");
    CHECK(std::string(mqttw::toString(ErrorKind::Unsupported)) == "unsupported");
}

TEST_CASE("a QoS is 0, 1 or 2 and nothing else") {
    CHECK(mqttw::qosFromInt(0) == QoS::AtMostOnce);
    CHECK(mqttw::qosFromInt(1) == QoS::AtLeastOnce);
    CHECK(mqttw::qosFromInt(2) == QoS::ExactlyOnce);
    CHECK(mqttw::toInt(QoS::ExactlyOnce) == 2);
    CHECK_THROWS_AS(mqttw::qosFromInt(3), Error);
    CHECK_THROWS_AS(mqttw::qosFromInt(-1), Error);
}

TEST_CASE("PublishOptions says only what it means to change") {
    const mqttw::PublishOptions none;
    CHECK_FALSE(none.qos.hasValue());
    CHECK_FALSE(none.retain.hasValue());

    const mqttw::PublishOptions withQos = mqttw::PublishOptions::withQos(QoS::ExactlyOnce);
    CHECK(withQos.qos.value() == QoS::ExactlyOnce);
    CHECK_FALSE(withQos.retain.hasValue());

    const mqttw::PublishOptions retained = mqttw::PublishOptions::retained();
    CHECK(retained.retain.value());
    CHECK_FALSE(retained.qos.hasValue());
}

TEST_CASE("Optional holds a value or does not, and says which") {
    Optional<std::string> empty;
    CHECK_FALSE(empty.hasValue());
    CHECK_FALSE(static_cast<bool>(empty));
    CHECK(empty.valueOr("fallback") == "fallback");
    CHECK_THROWS_AS(empty.value(), std::logic_error);

    Optional<std::string> full("here");
    CHECK(full.hasValue());
    CHECK(*full == "here");
    CHECK(full->size() == 4);
    CHECK(full.valueOr("fallback") == "here");

    empty = full;
    CHECK(empty.value() == "here");

    full.reset();
    CHECK_FALSE(full.hasValue());

    // Assigning an empty one over a full one has to destroy what was there.
    Optional<std::string> target("something");
    target = Optional<std::string>();
    CHECK_FALSE(target.hasValue());

    // Self-assignment must not leave it holding a destroyed string.
    Optional<std::string> self("mine");
    self = self;
    CHECK(self.value() == "mine");
}
