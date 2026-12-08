// What the unit tests cannot show: that libmosquitto is wired up correctly.
//
// These need a broker. The one in docker/compose.yml will do:
//
//   docker compose -f docker/compose.yml up -d
//   cmake -S . -B build -DMQTTW_INTEGRATION_TESTS=ON && cmake --build build
//   ctest --test-dir build -L integration -V
//
// MQTTW_HOST and MQTTW_PORT say where it is; localhost:1883 is assumed.
//
// Everything above the backend is already covered against FakeBackend, so
// these only have to go as far as the wire: a real connection, a real
// round trip, a real retained message, a real will.

#include "mqttw/client.hpp"

#include <catch2/catch.hpp>

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <memory>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include <unistd.h>  // getpid, for a topic no other run will use

using mqttw::Client;
using mqttw::Config;
using mqttw::LastWill;
using mqttw::Message;
using mqttw::PublishOptions;
using mqttw::QoS;

namespace {

const std::chrono::milliseconds kPatience(10000);

// A topic nothing else in the suite uses, so two runs cannot see each other's
// retained messages.
std::string uniqueRoot() {
    static std::atomic<int> counter(0);
    std::ostringstream root;
    root << "mqttw-test/" << static_cast<unsigned long>(::getpid()) << "/" << ++counter;
    return root.str();
}

Config brokerConfig(const std::string& clientId) {
    Config config = Config::fromEnvironment();
    if (config.host.empty()) config.host = "localhost";
    config.clientId = clientId + "-" + std::to_string(::getpid());
    config.qos = QoS::AtLeastOnce;
    config.keepAlive = std::chrono::seconds(5);
    config.reconnectMinDelay = std::chrono::milliseconds(100);
    return config;
}

template <typename Predicate>
bool waitUntil(Predicate predicate, std::chrono::milliseconds timeout = kPatience) {
    const std::chrono::steady_clock::time_point deadline =
        std::chrono::steady_clock::now() + timeout;
    while (std::chrono::steady_clock::now() < deadline) {
        if (predicate()) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    return predicate();
}

// Collects what arrives, from whichever thread the dispatcher is.
class Inbox {
public:
    void add(const Message& message) {
        std::lock_guard<std::mutex> lock(mutex_);
        messages_.push_back(message);
    }

    std::size_t size() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return messages_.size();
    }

    std::vector<Message> all() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return messages_;
    }

private:
    mutable std::mutex mutex_;
    std::vector<Message> messages_;
};

}  // namespace

TEST_CASE("a real broker answers, and says what it is", "[integration]") {
    std::unique_ptr<Client> client = mqttw::makeClient(brokerConfig("probe"));
    CHECK(client->backendName().find("libmosquitto/") == 0);

    client->start();
    REQUIRE(client->waitUntilConnected(kPatience));
    CHECK(client->isConnected());
    CHECK(client->stats().connects == 1);

    client->stop();
    CHECK_FALSE(client->isConnected());
}

TEST_CASE("a message published goes out and comes back", "[integration]") {
    const std::string root = uniqueRoot();

    std::unique_ptr<Client> client = mqttw::makeClient(brokerConfig("round-trip"));
    Inbox inbox;
    client->subscribe(root + "/+", [&](const Message& message) { inbox.add(message); },
                      mqttw::Optional<QoS>(QoS::AtLeastOnce));

    client->start();
    REQUIRE(client->waitUntilConnected(kPatience));

    REQUIRE(client->publish(root + "/one", "hello"));
    REQUIRE(client->publish(root + "/two", "again",
                            PublishOptions::withQos(QoS::ExactlyOnce)));

    REQUIRE(waitUntil([&] { return inbox.size() == 2; }));

    const std::vector<Message> arrived = inbox.all();
    CHECK(arrived[0].topic == root + "/one");
    CHECK(arrived[0].payload == "hello");
    CHECK_FALSE(arrived[0].retained);
    CHECK(arrived[1].payload == "again");

    CHECK(client->stats().published == 2);
    CHECK(client->stats().received == 2);
    client->stop();
}

TEST_CASE("a payload with no text in it survives the round trip", "[integration]") {
    const std::string root = uniqueRoot();
    std::unique_ptr<Client> client = mqttw::makeClient(brokerConfig("bytes"));

    std::string bytes;
    for (int i = 0; i < 256; ++i) bytes.push_back(static_cast<char>(i));

    Inbox inbox;
    client->subscribe(root + "/bytes", [&](const Message& message) { inbox.add(message); },
                      mqttw::Optional<QoS>(QoS::AtLeastOnce));
    client->start();
    REQUIRE(client->waitUntilConnected(kPatience));

    REQUIRE(client->publish(root + "/bytes", bytes));
    REQUIRE(waitUntil([&] { return inbox.size() == 1; }));
    CHECK(inbox.all()[0].payload == bytes);

    client->stop();
}

TEST_CASE("a retained message waits for a subscriber that was not there", "[integration]") {
    const std::string root = uniqueRoot();
    const std::string topic = root + "/retained";

    {
        std::unique_ptr<Client> writer = mqttw::makeClient(brokerConfig("writer"));
        writer->start();
        REQUIRE(writer->waitUntilConnected(kPatience));
        REQUIRE(writer->publish(topic, "kept", PublishOptions::retained()));
        writer->stop();
    }

    std::unique_ptr<Client> reader = mqttw::makeClient(brokerConfig("reader"));
    Inbox inbox;
    reader->subscribe(topic, [&](const Message& message) { inbox.add(message); },
                      mqttw::Optional<QoS>(QoS::AtLeastOnce));
    reader->start();
    REQUIRE(reader->waitUntilConnected(kPatience));

    REQUIRE(waitUntil([&] { return inbox.size() == 1; }));
    CHECK(inbox.all()[0].payload == "kept");
    CHECK(inbox.all()[0].retained);  // the broker says where it came from

    // An empty retained payload is how MQTT deletes one; leave nothing behind.
    REQUIRE(reader->publish(topic, "", PublishOptions::retained()));
    reader->stop();
}

TEST_CASE("the status topic says online, then offline, without being asked", "[integration]") {
    const std::string root = uniqueRoot();
    const std::string statusTopic = root + "/status";

    std::unique_ptr<Client> watcher = mqttw::makeClient(brokerConfig("watcher"));
    Inbox inbox;
    watcher->subscribe(statusTopic, [&](const Message& message) { inbox.add(message); },
                       mqttw::Optional<QoS>(QoS::AtLeastOnce));
    watcher->start();
    REQUIRE(watcher->waitUntilConnected(kPatience));

    {
        Config config = brokerConfig("announcer");
        LastWill will;
        will.topic = statusTopic;
        config.will = will;

        std::unique_ptr<Client> announcer = mqttw::makeClient(config);
        announcer->start();
        REQUIRE(announcer->waitUntilConnected(kPatience));
        REQUIRE(waitUntil([&] { return inbox.size() >= 1; }));
        CHECK(inbox.all()[0].payload == "online");

        announcer->stop();
    }

    REQUIRE(waitUntil([&] { return inbox.size() >= 2; }));
    CHECK(inbox.all().back().payload == "offline");

    REQUIRE(watcher->publish(statusTopic, "", PublishOptions::retained()));
    watcher->stop();
}

TEST_CASE("what was published with no broker goes out when there is one", "[integration]") {
    const std::string root = uniqueRoot();
    const std::string topic = root + "/queued";

    std::unique_ptr<Client> reader = mqttw::makeClient(brokerConfig("queue-reader"));
    Inbox inbox;
    reader->subscribe(topic, [&](const Message& message) { inbox.add(message); },
                      mqttw::Optional<QoS>(QoS::AtLeastOnce));
    reader->start();
    REQUIRE(reader->waitUntilConnected(kPatience));

    Config config = brokerConfig("queue-writer");
    config.offlineQueueSize = 10;
    std::unique_ptr<Client> writer = mqttw::makeClient(config);

    // Published between start() and the first connection, which is the case the
    // offline queue is for.
    writer->start();
    CHECK(writer->publish(topic, "queued-1"));
    CHECK(writer->publish(topic, "queued-2"));

    REQUIRE(writer->waitUntilConnected(kPatience));
    REQUIRE(waitUntil([&] { return inbox.size() >= 2; }));

    const std::vector<Message> arrived = inbox.all();
    CHECK(arrived[0].payload == "queued-1");
    CHECK(arrived[1].payload == "queued-2");

    writer->stop();
    reader->stop();
}

TEST_CASE("a broker that is not there is waited for, not complained about", "[integration]") {
    Config config = brokerConfig("nowhere");
    config.port = 1;  // nothing listens there
    config.reconnectMinDelay = std::chrono::milliseconds(50);
    config.reconnectMaxDelay = std::chrono::milliseconds(100);
    config.connectTimeout = std::chrono::milliseconds(500);

    std::unique_ptr<Client> client = mqttw::makeClient(config);

    std::atomic<int> warnings(0);
    client->setLogSink([&](mqttw::LogLevel level, const std::string&) {
        if (level == mqttw::LogLevel::Warning) ++warnings;
    });

    CHECK_NOTHROW(client->start());
    CHECK_FALSE(client->waitUntilConnected(std::chrono::milliseconds(300)));

    // It keeps trying, and it says so, and nothing has thrown.
    CHECK(waitUntil([&] { return warnings.load() >= 2; }, std::chrono::milliseconds(3000)));
    CHECK_FALSE(client->publish("mqttw-test/nowhere", "x"));
    CHECK(client->stats().publishDropped == 1);

    client->stop();
}

TEST_CASE("two clients in one process do not fight over the library", "[integration]") {
    // mosquitto_lib_init() is global, and this is the case that goes wrong
    // without the reference count in LibraryGuard: usually at shutdown.
    std::unique_ptr<Client> first = mqttw::makeClient(brokerConfig("twin-a"));
    std::unique_ptr<Client> second = mqttw::makeClient(brokerConfig("twin-b"));

    first->start();
    second->start();
    REQUIRE(first->waitUntilConnected(kPatience));
    REQUIRE(second->waitUntilConnected(kPatience));

    const std::string root = uniqueRoot();
    Inbox inbox;
    second->subscribe(root + "/#", [&](const Message& message) { inbox.add(message); },
                      mqttw::Optional<QoS>(QoS::AtLeastOnce));
    // Give the broker the subscription before publishing to it.
    std::this_thread::sleep_for(std::chrono::milliseconds(200));

    REQUIRE(first->publish(root + "/hello", "from the other one"));
    REQUIRE(waitUntil([&] { return inbox.size() == 1; }));

    first->stop();
    second->stop();
}
