// JSON payloads, against a fake backend: no broker and no socket.

#include "fake_backend.hpp"

#include "mqttw/backend.hpp"
#include "mqttw/error.hpp"
#include "mqttw/json.hpp"

#include <catch2/catch.hpp>

#include <atomic>
#include <chrono>
#include <memory>
#include <string>
#include <thread>

using mqttw::Client;
using mqttw::Config;
using mqttw::Error;
using mqttw::ErrorKind;
using mqttw::Message;
using mqttw::testing::FakeBackend;

namespace {

const std::chrono::milliseconds kPatience(2000);

template <typename Predicate>
bool waitUntil(Predicate predicate, std::chrono::milliseconds timeout = kPatience) {
    const std::chrono::steady_clock::time_point deadline =
        std::chrono::steady_clock::now() + timeout;
    while (std::chrono::steady_clock::now() < deadline) {
        if (predicate()) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return predicate();
}

Message messageWith(const std::string& topic, const std::string& payload) {
    Message message;
    message.topic = topic;
    message.payload = payload;
    return message;
}

class Harness {
public:
    Harness() {
        Config config;
        config.host = "a-fake-broker";
        config.clientId = "under-test";
        config.reconnectMinDelay = std::chrono::milliseconds(5);
        config.reconnectMaxDelay = std::chrono::milliseconds(20);

        std::unique_ptr<FakeBackend> owned(new FakeBackend);
        fake = owned.get();
        client = mqttw::makeClient(config, std::move(owned));
    }

    ~Harness() {
        try {
            client->stop();
        } catch (...) {
        }
    }

    void startAndConnect() {
        client->start();
        REQUIRE(fake->waitForConnectAttempts(1));
        fake->completeConnect();
        REQUIRE(client->waitUntilConnected(kPatience));
    }

    FakeBackend* fake;
    std::unique_ptr<Client> client;
};

}  // namespace

TEST_CASE("publishJson puts the value's text on the wire") {
    Harness harness;
    harness.startAndConnect();

    jsonw::JsonValue reading = jsonw::JsonValue::createEmptyObject();
    reading.setInt("count", 17);
    reading.setString("shelf", "A4");

    CHECK(mqttw::publishJson(*harness.client, "stock/42", reading));
    REQUIRE(harness.fake->waitForPublished(1));

    const std::string payload = harness.fake->published()[0].payload;
    CHECK(payload.find("\"count\": 17") != std::string::npos);
    CHECK(payload.find("\"shelf\": \"A4\"") != std::string::npos);
    // json-c's compact form still puts a space after a colon; what makes it
    // compact is that it is one line.
    CHECK(payload.find('\n') == std::string::npos);

    CHECK(mqttw::publishPrettyJson(*harness.client, "stock/42", reading));
    REQUIRE(harness.fake->waitForPublished(2));
    CHECK(harness.fake->published()[1].payload.find('\n') != std::string::npos);
}

TEST_CASE("publishJson refuses what publish refuses") {
    Harness harness;
    harness.startAndConnect();

    const jsonw::JsonValue value = jsonw::JsonValue::createEmptyObject();
    CHECK_THROWS_AS(mqttw::publishJson(*harness.client, "a/+/b", value), Error);
}

TEST_CASE("parseJson reads the payload, and names the topic when it cannot") {
    const jsonw::JsonValue parsed =
        mqttw::parseJson(messageWith("stock/42", "{\"count\": 17}"));
    CHECK(parsed.getInt("count") == 17);

    try {
        mqttw::parseJson(messageWith("stock/42", "not json at all"));
        FAIL("it should have thrown");
    } catch (const Error& error) {
        CHECK(error.kind() == ErrorKind::Payload);
        CHECK(std::string(error.what()).find("stock/42") != std::string::npos);
        // The payload is the application's data, and may be anything: it does
        // not go into a message that will end up in a log file.
        CHECK(std::string(error.what()).find("not json at all") == std::string::npos);
    }
}

TEST_CASE("jsonHandler hands a parsed payload to the handler") {
    Harness harness;

    std::mutex seenMutex;
    std::string seenTopic;
    int seenCount = 0;

    harness.client->subscribe(
        "stock/+", mqttw::jsonHandler([&](const Message& message,
                                          const jsonw::JsonValue& json) {
            std::lock_guard<std::mutex> lock(seenMutex);
            seenTopic = message.topic;
            seenCount = json.getInt("count");
        }));

    harness.startAndConnect();
    harness.fake->deliver("stock/42", "{\"count\": 17}");

    REQUIRE(waitUntil([&] {
        std::lock_guard<std::mutex> lock(seenMutex);
        return seenCount == 17;
    }));
    std::lock_guard<std::mutex> lock(seenMutex);
    CHECK(seenTopic == "stock/42");
}

TEST_CASE("a payload that is not JSON does not reach the handler, and is not silent") {
    Harness harness;
    std::atomic<int> handled(0);

    harness.client->subscribe("stock/+",
                              mqttw::jsonHandler([&](const Message&,
                                                     const jsonw::JsonValue&) {
                                  ++handled;
                              }));

    harness.startAndConnect();
    harness.fake->deliver("stock/42", "{ this is not json");

    // Counted where a health check can see it, and logged - never silent, and
    // never fatal.
    CHECK(waitUntil([&] { return harness.client->stats().handlerErrors == 1; }));
    CHECK(handled.load() == 0);

    harness.fake->deliver("stock/42", "{\"count\": 1}");
    CHECK(waitUntil([&] { return handled.load() == 1; }));
}

TEST_CASE("a handler may be given somewhere to put a payload it cannot read") {
    Harness harness;
    std::atomic<int> handled(0);
    std::atomic<int> rejected(0);

    harness.client->subscribe(
        "stock/+",
        mqttw::jsonHandler([&](const Message&, const jsonw::JsonValue&) { ++handled; },
                           [&](const Message&) { ++rejected; }));

    harness.startAndConnect();
    harness.fake->deliver("stock/42", "nonsense");

    CHECK(waitUntil([&] { return rejected.load() == 1; }));
    CHECK(handled.load() == 0);
    // It was dealt with, so it is not a handler error.
    CHECK(harness.client->stats().handlerErrors == 0);
}

TEST_CASE("jsonHandler without a handler is a mistake worth refusing") {
    CHECK_THROWS_AS(mqttw::jsonHandler(mqttw::JsonMessageHandler()), Error);
}
