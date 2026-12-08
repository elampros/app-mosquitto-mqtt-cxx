#include "mqttw/error.hpp"
#include "mqttw/topic.hpp"

#include <catch2/catch.hpp>

#include <string>

using mqttw::Error;
using mqttw::ErrorKind;
namespace topic = mqttw::topic;

TEST_CASE("a topic to publish to has no wildcards in it") {
    CHECK(topic::isValidName("sensor/42/temperature"));
    CHECK(topic::isValidName("a"));
    CHECK(topic::isValidName("/"));           // two empty levels, and legal
    CHECK(topic::isValidName("a//b"));        // an empty level in the middle, legal
    CHECK(topic::isValidName("$SYS/broker/uptime"));

    CHECK_FALSE(topic::isValidName(""));
    CHECK_FALSE(topic::isValidName("sensor/+/temperature"));
    CHECK_FALSE(topic::isValidName("sensor/#"));
    CHECK_FALSE(topic::isValidName(std::string("a\0b", 3)));
    CHECK_FALSE(topic::isValidName(std::string(topic::kMaxLength + 1, 'x')));
    CHECK(topic::isValidName(std::string(topic::kMaxLength, 'x')));
}

TEST_CASE("the reason a topic was refused says what to do about it") {
    std::string reason;
    REQUIRE_FALSE(topic::isValidName("sensor/+/temp", &reason));
    CHECK(reason.find("wildcard") != std::string::npos);

    reason.clear();
    REQUIRE_FALSE(topic::isValidFilter("sensor/#/temp", &reason));
    CHECK(reason.find("last level") != std::string::npos);
}

TEST_CASE("a wildcard has to be a whole level of a filter") {
    CHECK(topic::isValidFilter("sensor/+/temperature"));
    CHECK(topic::isValidFilter("sensor/#"));
    CHECK(topic::isValidFilter("#"));
    CHECK(topic::isValidFilter("+"));
    CHECK(topic::isValidFilter("+/+/+"));
    CHECK(topic::isValidFilter("sensor/42/temperature"));

    CHECK_FALSE(topic::isValidFilter("sensor/a+/temp"));
    CHECK_FALSE(topic::isValidFilter("sensor/+a/temp"));
    CHECK_FALSE(topic::isValidFilter("sensor/#/temp"));
    CHECK_FALSE(topic::isValidFilter("sensor/a#"));
    CHECK_FALSE(topic::isValidFilter(""));
}

TEST_CASE("requireValid throws an Error that names the topic and the rule") {
    CHECK_THROWS_AS(topic::requireValidName("a/+/b"), Error);
    CHECK_THROWS_AS(topic::requireValidFilter("a/#/b"), Error);
    CHECK_NOTHROW(topic::requireValidName("a/b"));
    CHECK_NOTHROW(topic::requireValidFilter("a/#"));

    try {
        topic::requireValidName("a/+/b");
        FAIL("it should have thrown");
    } catch (const Error& error) {
        CHECK(error.kind() == ErrorKind::Topic);
        CHECK(std::string(error.what()).find("a/+/b") != std::string::npos);
    }
}

TEST_CASE("a literal filter matches only itself") {
    CHECK(topic::matches("sensor/42/temp", "sensor/42/temp"));
    CHECK_FALSE(topic::matches("sensor/42/temp", "sensor/43/temp"));
    CHECK_FALSE(topic::matches("sensor/42", "sensor/42/temp"));
    CHECK_FALSE(topic::matches("sensor/42/temp", "sensor/42"));
}

TEST_CASE("'+' stands for exactly one level") {
    CHECK(topic::matches("sensor/+/temp", "sensor/42/temp"));
    CHECK(topic::matches("sensor/+/temp", "sensor//temp"));  // an empty level is a level
    CHECK(topic::matches("+/+/+", "a/b/c"));

    CHECK_FALSE(topic::matches("sensor/+/temp", "sensor/42/43/temp"));
    CHECK_FALSE(topic::matches("sensor/+/temp", "sensor/temp"));
    CHECK_FALSE(topic::matches("sensor/+", "sensor"));
}

TEST_CASE("'#' stands for this level and every level below it") {
    CHECK(topic::matches("sensor/#", "sensor/42/temp"));
    CHECK(topic::matches("sensor/#", "sensor/42"));
    CHECK(topic::matches("sensor/#", "sensor/"));

    // The one everybody gets wrong, and it is in the specification: the parent
    // level matches too.
    CHECK(topic::matches("sensor/#", "sensor"));

    CHECK(topic::matches("#", "anything/at/all"));
    CHECK_FALSE(topic::matches("sensor/#", "sensors/42"));
}

TEST_CASE("a wildcard at the first level does not reach the broker's own topics") {
    CHECK_FALSE(topic::matches("#", "$SYS/broker/uptime"));
    CHECK_FALSE(topic::matches("+/broker/uptime", "$SYS/broker/uptime"));

    // Asked for by name, it is an ordinary topic.
    CHECK(topic::matches("$SYS/#", "$SYS/broker/uptime"));
    CHECK(topic::matches("$SYS/+/uptime", "$SYS/broker/uptime"));
}

TEST_CASE("nothing matches what cannot be a filter or a topic") {
    CHECK_FALSE(topic::matches("a/#/b", "a/x/b"));  // not a filter
    CHECK_FALSE(topic::matches("a/+/b", "a/+/b"));  // not a topic
    CHECK_FALSE(topic::matches("", ""));
}
