// The library's own decisions, tested without a broker.
//
// Everything here runs against FakeBackend, so each case is deterministic and
// takes a millisecond: the client is driven to the exact state the case is
// about - connected, disconnected, reconnecting, full - and asked what it did.

#include "fake_backend.hpp"

#include "mqttw/backend.hpp"
#include "mqttw/client.hpp"
#include "mqttw/error.hpp"

#include <catch2/catch.hpp>

#include <atomic>
#include <chrono>
#include <memory>
#include <string>
#include <thread>
#include <vector>

using mqttw::Client;
using mqttw::Config;
using mqttw::Error;
using mqttw::ErrorKind;
using mqttw::LastWill;
using mqttw::LogLevel;
using mqttw::Message;
using mqttw::PublishOptions;
using mqttw::QoS;
using mqttw::testing::FakeBackend;

namespace {

const std::chrono::milliseconds kPatience(2000);

Config testConfig() {
    Config config;
    config.host = "a-fake-broker";
    config.clientId = "under-test";
    // Short enough that a retry happens while the test watches, long enough
    // that it is not a spin.
    config.reconnectMinDelay = std::chrono::milliseconds(5);
    config.reconnectMaxDelay = std::chrono::milliseconds(20);
    config.connectTimeout = std::chrono::milliseconds(500);
    return config;
}

// Poll instead of sleeping a fixed amount: the test is then as fast as the
// machine and still passes on a slow one.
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

// A client and the fake that drives it, stopped on the way out whatever the
// test did.
class Harness {
public:
    explicit Harness(const Config& config) {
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

// ---------------------------------------------------------------------------
//  what is refused, and when
// ---------------------------------------------------------------------------

TEST_CASE("a client with no backend, or an unusable config, is refused at once") {
    CHECK_THROWS_AS(mqttw::makeClient(testConfig(), std::unique_ptr<mqttw::Backend>()),
                    Error);

    Config noHost;
    CHECK_THROWS_AS(
        mqttw::makeClient(noHost, std::unique_ptr<mqttw::Backend>(new FakeBackend)),
        Error);
}

TEST_CASE("publishing before start() is a mistake in the program, so it is said so") {
    Harness harness(testConfig());

    try {
        harness.client->publish("a/b", "x");
        FAIL("it should have thrown");
    } catch (const Error& error) {
        CHECK(error.kind() == ErrorKind::State);
    }
}

TEST_CASE("a topic or a payload that cannot work is refused before anything is sent") {
    Harness harness(testConfig());
    harness.startAndConnect();

    CHECK_THROWS_AS(harness.client->publish("a/+/b", "x"), Error);
    CHECK_THROWS_AS(harness.client->publish("", "x"), Error);
    CHECK_THROWS_AS(harness.client->subscribe("a/#/b", [](const Message&) {}), Error);
    CHECK_THROWS_AS(harness.client->subscribe("a/b", mqttw::MessageHandler()), Error);

    Config config = testConfig();
    config.maxPayloadBytes = 8;
    Harness small(config);
    small.startAndConnect();
    CHECK(small.client->publish("a/b", "12345678"));
    CHECK_THROWS_AS(small.client->publish("a/b", "123456789"), Error);

    CHECK(harness.fake->published().empty());
}

// ---------------------------------------------------------------------------
//  subscriptions outlive connections
// ---------------------------------------------------------------------------

TEST_CASE("a filter asked for before the first connection is asked of the broker on it") {
    Harness harness(testConfig());

    harness.client->subscribe("sensor/+/temp", [](const Message&) {},
                              mqttw::Optional<QoS>(QoS::AtLeastOnce));
    CHECK(harness.fake->subscribed().empty());  // nothing to ask yet

    harness.startAndConnect();

    REQUIRE(harness.fake->waitForSubscribed(1));
    const std::vector<FakeBackend::Subscribed> asked = harness.fake->subscribed();
    REQUIRE(asked.size() == 1);
    CHECK(asked[0].filter == "sensor/+/temp");
    CHECK(asked[0].qos == QoS::AtLeastOnce);
}

TEST_CASE("every filter is asked for again after a reconnect") {
    Harness harness(testConfig());
    harness.client->subscribe("a/#", [](const Message&) {});
    harness.startAndConnect();
    REQUIRE(harness.fake->waitForSubscribed(1));

    harness.fake->dropConnection();

    // The client comes back on its own, without being told to.
    REQUIRE(harness.fake->waitForConnectAttempts(2));
    harness.fake->completeConnect();
    REQUIRE(harness.client->waitUntilConnected(kPatience));

    REQUIRE(harness.fake->waitForSubscribed(2));
    CHECK(harness.fake->subscribed()[1].filter == "a/#");
    CHECK(harness.client->stats().disconnects == 1);
    CHECK(harness.client->stats().connects == 2);
}

TEST_CASE("two subscriptions may share a filter, and the broker is asked for the higher QoS") {
    Harness harness(testConfig());
    harness.client->subscribe("a/b", [](const Message&) {},
                              mqttw::Optional<QoS>(QoS::AtMostOnce));
    harness.client->subscribe("a/b", [](const Message&) {},
                              mqttw::Optional<QoS>(QoS::ExactlyOnce));
    harness.startAndConnect();

    REQUIRE(harness.fake->waitForSubscribed(1));
    const std::vector<FakeBackend::Subscribed> asked = harness.fake->subscribed();
    CHECK(asked.size() == 1);  // one filter, asked once
    CHECK(asked[0].qos == QoS::ExactlyOnce);
}

// ---------------------------------------------------------------------------
//  delivery
// ---------------------------------------------------------------------------

TEST_CASE("a message goes to the handlers whose filter matches it, and to no others") {
    Harness harness(testConfig());

    std::vector<std::string> matched;
    std::vector<std::string> other;
    std::mutex seenMutex;

    harness.client->subscribe("sensor/+/temp", [&](const Message& message) {
        std::lock_guard<std::mutex> lock(seenMutex);
        matched.push_back(message.topic + "=" + message.payload);
    });
    harness.client->subscribe("alarm/#", [&](const Message& message) {
        std::lock_guard<std::mutex> lock(seenMutex);
        other.push_back(message.topic);
    });

    harness.startAndConnect();

    harness.fake->deliver("sensor/42/temp", "21.5");
    harness.fake->deliver("sensor/43/humidity", "80");

    REQUIRE(waitUntil([&] {
        std::lock_guard<std::mutex> lock(seenMutex);
        return matched.size() == 1;
    }));

    std::lock_guard<std::mutex> lock(seenMutex);
    CHECK(matched[0] == "sensor/42/temp=21.5");
    CHECK(other.empty());
    CHECK(harness.client->stats().received == 2);
}

TEST_CASE("both handlers of a shared filter are called") {
    Harness harness(testConfig());
    std::atomic<int> calls(0);
    harness.client->subscribe("a/b", [&](const Message&) { ++calls; });
    harness.client->subscribe("a/b", [&](const Message&) { ++calls; });
    harness.startAndConnect();

    harness.fake->deliver("a/b", "x");
    CHECK(waitUntil([&] { return calls.load() == 2; }));
}

TEST_CASE("a handler that throws is counted, and the handlers after it still run") {
    Harness harness(testConfig());
    std::atomic<bool> ranAfter(false);

    harness.client->subscribe("a/b",
                              [](const Message&) { throw std::runtime_error("no"); });
    harness.client->subscribe("a/b", [&](const Message&) { ranAfter = true; });

    harness.startAndConnect();
    harness.fake->deliver("a/b", "x");

    CHECK(waitUntil([&] { return ranAfter.load(); }));
    CHECK(waitUntil([&] { return harness.client->stats().handlerErrors == 1; }));
}

TEST_CASE("unsubscribing stops delivery, and gives the filter back only when nobody wants it") {
    Harness harness(testConfig());
    std::atomic<int> first(0);
    std::atomic<int> second(0);

    const mqttw::SubscriptionId a =
        harness.client->subscribe("a/b", [&](const Message&) { ++first; });
    const mqttw::SubscriptionId b =
        harness.client->subscribe("a/b", [&](const Message&) { ++second; });

    harness.startAndConnect();
    REQUIRE(harness.fake->waitForSubscribed(1));

    harness.client->unsubscribe(a);
    harness.fake->deliver("a/b", "x");
    CHECK(waitUntil([&] { return second.load() == 1; }));
    CHECK(first.load() == 0);

    // The broker still has to send it: the other subscription needs it.
    CHECK(harness.fake->unsubscribed().empty());

    harness.client->unsubscribe(b);
    REQUIRE(harness.fake->waitForUnsubscribed(1));
    CHECK(harness.fake->unsubscribed()[0] == "a/b");

    harness.client->unsubscribe(a);  // again: ignored, not an error
    CHECK(harness.fake->unsubscribed().size() == 1);
}

TEST_CASE("the incoming queue has a bottom, and the client says when it is reached") {
    Config config = testConfig();
    config.incomingQueueSize = 2;
    Harness harness(config);

    std::atomic<bool> release(false);
    std::atomic<int> handled(0);
    harness.client->subscribe("a/b", [&](const Message&) {
        ++handled;
        while (!release.load()) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    });

    harness.startAndConnect();

    // The first message occupies the handler; the next two fill the queue; the
    // rest have nowhere to go.
    for (int i = 0; i < 6; ++i) harness.fake->deliver("a/b", "x");

    CHECK(waitUntil([&] { return harness.client->stats().receiveDropped >= 1; }));
    CHECK(harness.client->stats().received == 6);

    release = true;
}

// ---------------------------------------------------------------------------
//  publishing with and without a broker
// ---------------------------------------------------------------------------

TEST_CASE("publishing while connected hands the message over with the right flags") {
    Config config = testConfig();
    config.qos = QoS::AtLeastOnce;
    config.retain = false;
    Harness harness(config);
    harness.startAndConnect();

    CHECK(harness.client->publish("a/b", "one"));
    CHECK(harness.client->publish("a/b", "two", PublishOptions::retained()));
    CHECK(harness.client->publish("a/b", "three",
                                  PublishOptions::withQos(QoS::ExactlyOnce)));

    REQUIRE(harness.fake->waitForPublished(3));
    const std::vector<FakeBackend::Published> sent = harness.fake->published();
    CHECK(sent[0].qos == QoS::AtLeastOnce);
    CHECK_FALSE(sent[0].retain);
    CHECK(sent[1].retain);
    CHECK(sent[1].qos == QoS::AtLeastOnce);  // the default still applies
    CHECK(sent[2].qos == QoS::ExactlyOnce);
    CHECK(harness.client->stats().published == 3);
}

TEST_CASE("with no offline queue, a message published while the broker is away is lost and said so") {
    Harness harness(testConfig());
    harness.startAndConnect();
    harness.fake->dropConnection();
    REQUIRE(waitUntil([&] { return !harness.client->isConnected(); }));

    CHECK_FALSE(harness.client->publish("a/b", "x"));
    CHECK(harness.client->stats().publishDropped == 1);
    CHECK(harness.client->stats().publishQueued == 0);
}

TEST_CASE("with an offline queue, it waits for the next connection and then goes out in order") {
    Config config = testConfig();
    config.offlineQueueSize = 3;
    Harness harness(config);

    harness.client->start();
    REQUIRE(harness.fake->waitForConnectAttempts(1));

    // Published before there has ever been a connection.
    CHECK(harness.client->publish("a/b", "first"));
    CHECK(harness.client->publish("a/b", "second"));
    CHECK(harness.client->stats().publishQueued == 2);
    CHECK(harness.fake->published().empty());

    harness.fake->completeConnect();
    REQUIRE(harness.fake->waitForPublished(2));

    const std::vector<FakeBackend::Published> sent = harness.fake->published();
    CHECK(sent[0].payload == "first");
    CHECK(sent[1].payload == "second");

    // The counter is updated once the whole flush is done, which is just after
    // the last message went out, so wait for it rather than reading it in the
    // gap.
    CHECK(waitUntil([&] { return harness.client->stats().published == 2; }));
}

TEST_CASE("an offline queue that is full drops, rather than growing until the process dies") {
    Config config = testConfig();
    config.offlineQueueSize = 2;
    Harness harness(config);
    harness.startAndConnect();
    harness.fake->dropConnection();
    REQUIRE(waitUntil([&] { return !harness.client->isConnected(); }));

    CHECK(harness.client->publish("a/b", "1"));
    CHECK(harness.client->publish("a/b", "2"));
    CHECK_FALSE(harness.client->publish("a/b", "3"));

    CHECK(harness.client->stats().publishQueued == 2);
    CHECK(harness.client->stats().publishDropped == 1);
}

TEST_CASE("waitUntilDrained() is what a program that publishes and exits needs") {
    Config config = testConfig();
    config.offlineQueueSize = 4;
    Harness harness(config);

    // Nothing started, so nothing queued: there is nothing to drain, and
    // saying so costs no wait.
    CHECK(harness.client->waitUntilDrained(std::chrono::milliseconds(0)));

    harness.client->start();
    REQUIRE(harness.fake->waitForConnectAttempts(1));

    // Published before there was ever a connection, which is the case that
    // loses the message without this call.
    CHECK(harness.client->publish("a/b", "x"));
    CHECK_FALSE(harness.client->waitUntilDrained(std::chrono::milliseconds(20)));

    std::thread connector([&] {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
        harness.fake->completeConnect();
    });

    CHECK(harness.client->waitUntilDrained(kPatience));
    CHECK(harness.fake->published().size() == 1);
    connector.join();
}

TEST_CASE("after stop() there is nothing left to drain, because it was dropped") {
    Config config = testConfig();
    config.offlineQueueSize = 2;
    Harness harness(config);

    harness.client->start();
    REQUIRE(harness.fake->waitForConnectAttempts(1));
    CHECK(harness.client->publish("a/b", "x"));

    harness.client->stop();

    // stop() does not wait for a broker, so what was still queued is gone and
    // is counted. Draining then has nothing to do and says so at once, rather
    // than holding the caller for the whole timeout on the way out.
    const std::chrono::steady_clock::time_point before = std::chrono::steady_clock::now();
    CHECK(harness.client->waitUntilDrained(std::chrono::milliseconds(2000)));
    CHECK(std::chrono::steady_clock::now() - before < std::chrono::milliseconds(500));
    CHECK(harness.client->stats().publishDropped == 1);
}

TEST_CASE("draining waits for the broker's acknowledgement, not just for the handover") {
    Harness harness(testConfig());
    harness.fake->setPublishCompletesAtOnce(false);
    harness.startAndConnect();

    CHECK(harness.client->publish("a/b", "x", PublishOptions::withQos(QoS::ExactlyOnce)));
    REQUIRE(harness.fake->waitForPublished(1));

    // The message has been handed over, so the queue is empty - and it is still
    // not done with. This is the case that loses a QoS ExactlyOnce message on
    // the way out of a program: MQTT discards a handshake that never finished.
    CHECK_FALSE(harness.client->waitUntilDrained(std::chrono::milliseconds(20)));

    harness.fake->completePublish(harness.fake->published()[0].id);
    CHECK(harness.client->waitUntilDrained(kPatience));
}

TEST_CASE("a connection that goes while a message is in flight does not leave a waiter stuck") {
    Harness harness(testConfig());
    harness.fake->setPublishCompletesAtOnce(false);
    harness.startAndConnect();

    CHECK(harness.client->publish("a/b", "x", PublishOptions::withQos(QoS::AtLeastOnce)));
    REQUIRE(harness.fake->waitForPublished(1));

    // The acknowledgement was going to come over a connection that no longer
    // exists, so waiting for it would be waiting for ever.
    harness.fake->dropConnection();
    CHECK(harness.client->waitUntilDrained(kPatience));
}

TEST_CASE("with no offline queue there is never anything to drain") {
    Harness harness(testConfig());
    harness.startAndConnect();
    CHECK(harness.client->waitUntilDrained(std::chrono::milliseconds(0)));
}

// ---------------------------------------------------------------------------
//  the reconnect loop
// ---------------------------------------------------------------------------

TEST_CASE("an attempt that the backend could not even start is tried again") {
    Harness harness(testConfig());
    harness.fake->setConnectStarts(false);

    harness.client->start();

    // No event will come back for these, so only the client's own backoff can
    // produce the next one.
    CHECK(harness.fake->waitForConnectAttempts(3));
    CHECK_FALSE(harness.client->isConnected());
}

TEST_CASE("an attempt the broker refuses is tried again") {
    Harness harness(testConfig());
    harness.client->start();

    REQUIRE(harness.fake->waitForConnectAttempts(1));
    harness.fake->failConnect("not authorised");
    REQUIRE(harness.fake->waitForConnectAttempts(2));

    harness.fake->completeConnect();
    CHECK(harness.client->waitUntilConnected(kPatience));
}

TEST_CASE("an attempt that is never answered either way is given up on and retried") {
    Config config = testConfig();
    config.connectTimeout = std::chrono::milliseconds(40);
    Harness harness(config);

    // The fake takes the attempt and then says nothing at all, which is what a
    // firewall that drops packets looks like. Without a deadline the client
    // would wait for ever.
    harness.client->start();
    CHECK(harness.fake->waitForConnectAttempts(2));
}

TEST_CASE("waitUntilConnected() gives up when there is nothing to wait for") {
    Harness harness(testConfig());
    CHECK_FALSE(harness.client->waitUntilConnected(std::chrono::milliseconds(10)));

    harness.client->start();
    CHECK_FALSE(harness.client->waitUntilConnected(std::chrono::milliseconds(10)));

    harness.fake->completeConnect();
    CHECK(harness.client->waitUntilConnected(kPatience));
}

// ---------------------------------------------------------------------------
//  the status topic
// ---------------------------------------------------------------------------

TEST_CASE("the online status goes out on every connect and the offline status on stop") {
    Config config = testConfig();
    LastWill will;
    will.topic = "app/status";
    config.will = will;

    Harness harness(config);
    harness.startAndConnect();

    REQUIRE(harness.fake->waitForPublished(1));
    CHECK(harness.fake->published()[0].topic == "app/status");
    CHECK(harness.fake->published()[0].payload == "online");
    CHECK(harness.fake->published()[0].retain);

    harness.client->stop();

    const std::vector<FakeBackend::Published> sent = harness.fake->published();
    REQUIRE(sent.size() == 2);
    CHECK(sent[1].payload == "offline");
    CHECK(sent[1].retain);
    CHECK(harness.fake->isClosed());
}

TEST_CASE("a will with no online payload says nothing on connect") {
    Config config = testConfig();
    LastWill will;
    will.topic = "app/status";
    will.onlinePayload = mqttw::Optional<std::string>();
    config.will = will;

    Harness harness(config);
    harness.startAndConnect();
    harness.client->publish("a/b", "x");

    REQUIRE(harness.fake->waitForPublished(1));
    CHECK(harness.fake->published()[0].topic == "a/b");
}

// ---------------------------------------------------------------------------
//  stopping
// ---------------------------------------------------------------------------

TEST_CASE("stop() runs the handlers of what has already arrived before it returns") {
    Harness harness(testConfig());
    std::atomic<int> handled(0);
    harness.client->subscribe("a/#", [&](const Message&) {
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
        ++handled;
    });
    harness.startAndConnect();

    for (int i = 0; i < 5; ++i) harness.fake->deliver("a/b", "x");
    harness.client->stop();

    // Not "eventually": by the time stop() has returned. That is what lets a
    // handler capture something the caller destroys next.
    CHECK(handled.load() == 5);
}

TEST_CASE("stop() can be called twice, and start() after it is refused") {
    Harness harness(testConfig());
    harness.startAndConnect();

    harness.client->stop();
    CHECK_NOTHROW(harness.client->stop());
    CHECK_THROWS_AS(harness.client->start(), Error);
    CHECK_THROWS_AS(harness.client->publish("a/b", "x"), Error);
}

TEST_CASE("stopping with messages still waiting for a broker counts them as lost") {
    Config config = testConfig();
    config.offlineQueueSize = 4;
    Harness harness(config);

    harness.client->start();
    REQUIRE(harness.fake->waitForConnectAttempts(1));
    CHECK(harness.client->publish("a/b", "never sent"));

    harness.client->stop();
    CHECK(harness.client->stats().publishDropped == 1);
}

TEST_CASE("a client that is dropped without being stopped still stops itself") {
    FakeBackend* fake = 0;
    {
        std::unique_ptr<FakeBackend> owned(new FakeBackend);
        fake = owned.get();
        // The fake outlives the client here only because the test owns the
        // pointer; the client owns the object, so this has to be read before
        // the scope ends.
        std::unique_ptr<Client> client = mqttw::makeClient(testConfig(), std::move(owned));
        client->start();
        REQUIRE(fake->waitForConnectAttempts(1));
        fake->completeConnect();
        REQUIRE(client->waitUntilConnected(kPatience));
    }
    // If the destructor had not stopped it, this process would still have two
    // threads in it and the test binary would hang on the way out.
    SUCCEED("the destructor stopped it");
}

// ---------------------------------------------------------------------------
//  the log sink
// ---------------------------------------------------------------------------

TEST_CASE("the client's log lines reach the sink the program gave") {
    // Declared before the client, and so destroyed after it: stop() logs, and
    // the destructor calls stop(), so whatever a sink captures has to outlive
    // the client. Written the other way round, this test is a use-after-free -
    // and so is the program that copies it.
    std::mutex linesMutex;
    std::vector<std::string> lines;

    Harness harness(testConfig());
    harness.client->setLogSink([&](LogLevel level, const std::string& message) {
        std::lock_guard<std::mutex> lock(linesMutex);
        lines.push_back(std::string(mqttw::toString(level)) + ": " + message);
    });

    harness.startAndConnect();
    harness.fake->dropConnection();

    REQUIRE(waitUntil([&] {
        std::lock_guard<std::mutex> lock(linesMutex);
        for (std::size_t i = 0; i < lines.size(); ++i) {
            if (lines[i].find("is gone") != std::string::npos) return true;
        }
        return false;
    }));

    std::lock_guard<std::mutex> lock(linesMutex);
    bool sawConnecting = false;
    for (std::size_t i = 0; i < lines.size(); ++i) {
        if (lines[i].find("connecting to mqtt://a-fake-broker:1883") != std::string::npos) {
            sawConnecting = true;
        }
    }
    CHECK(sawConnecting);
}
