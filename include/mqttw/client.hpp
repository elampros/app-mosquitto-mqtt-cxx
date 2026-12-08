// mqttw - the header an application includes.
//
// This is the whole interface, and it is the point of the library: there is no
// mosquitto.h behind it, no mosquitto type in any signature, and nothing the
// application has to link. Code written against it cannot acquire a dependency
// on the MQTT library underneath by accident, because it is never told which
// one that is.
//
//   mqttw::Config config;
//   config.host     = "broker.internal";
//   config.clientId = "stock-counter";
//
//   std::unique_ptr<mqttw::Client> client = mqttw::makeClient(config);
//
//   client->subscribe("stock/+/count", [](const mqttw::Message& message) {
//       std::cout << message.topic << " -> " << message.payload << "\n";
//   });
//
//   client->start();                            // returns at once
//   client->publish("stock/42/count", "17");    // before or after connecting
//   ...
//   client->stop();
//
// start() never blocks and never throws because the broker is down: it starts
// trying, and keeps trying. Everything else works the same whether there is a
// connection or not.
//
// https://github.com/elampros/app-mosquitto-mqtt-cxx

#ifndef MQTTW_CLIENT_HPP
#define MQTTW_CLIENT_HPP

#include "mqttw/compat.hpp"
#include "mqttw/config.hpp"
#include "mqttw/error.hpp"
#include "mqttw/topic.hpp"
#include "mqttw/types.hpp"
#include "mqttw/version.hpp"

#include <chrono>
#include <cstdint>
#include <memory>
#include <string>

namespace mqttw {

// What a part of a program needs in order to say something.
//
// Taking this, rather than the whole Client, is how a service says that it
// publishes and does not run the connection: it cannot start it, stop it, or
// subscribe behind its owner's back, and a test can hand it two lines of
// recording double.
//
// Implementations are thread-safe: any number of threads may publish at once.
class Publisher {
public:
    virtual ~Publisher() {}

    // Hand a message over, without waiting for the broker to acknowledge it.
    //
    // Returns true when the message was handed to the connection, or put on the
    // offline queue if Config::offlineQueueSize allows it. Returns false when
    // it was dropped, which happens when there is no connection and no room to
    // keep it - a broker that is not there must not make a program's own work
    // fail, so this is a return value and not an exception.
    //
    // true is not a delivery receipt. With QoS AtMostOnce nothing is ever
    // acknowledged; with the others the acknowledgement arrives later and this
    // call does not wait for it.
    //
    // Throws Error only when the call itself cannot be made sense of:
    // ErrorKind::Topic for an empty topic or one with a wildcard in it,
    // ErrorKind::Payload for a payload over Config::maxPayloadBytes, and
    // ErrorKind::State on a client that was never started or has been stopped -
    // that one is a mistake in the program, not a state of the network, and
    // silently dropping the message would hide it.
    bool publish(const std::string& topic, const std::string& payload,
                 const PublishOptions& options = PublishOptions()) {
        return doPublish(topic, payload, options);
    }

protected:
    virtual bool doPublish(const std::string& topic, const std::string& payload,
                           const PublishOptions& options) = 0;
};

// What a part of a program needs in order to listen.
class Subscriber {
public:
    virtual ~Subscriber() {}

    // Register `handler` for every message whose topic matches `filter`.
    //
    // May be called before start(), which is the usual way: subscriptions made
    // first are in place by the time the first message can arrive, and none is
    // missed. They are re-sent to the broker after every reconnect, so a
    // program subscribes once and not once per connection.
    //
    // `qos` left empty means Config::qos. Two subscriptions may use the same
    // filter; both handlers are called.
    //
    // Throws Error(ErrorKind::Topic) for a filter MQTT does not allow.
    SubscriptionId subscribe(const std::string& filter, MessageHandler handler,
                             Optional<QoS> qos = Optional<QoS>()) {
        return doSubscribe(filter, handler, qos);
    }

    // Take a subscription back. An id that is not there is ignored, so this can
    // be called twice.
    //
    // A handler may still be called once more after this returns, for a message
    // that was already waiting in the queue when the call was made. Code whose
    // handler captures something that is about to be destroyed has to outlive
    // that, or use stop(), which does not return until the queue is empty.
    void unsubscribe(SubscriptionId id) { doUnsubscribe(id); }

protected:
    virtual SubscriptionId doSubscribe(const std::string& filter, MessageHandler handler,
                                       Optional<QoS> qos) = 0;
    virtual void doUnsubscribe(SubscriptionId id) = 0;
};

// Counters since start(), for a health endpoint or a log line every minute.
//
// They are the only honest answer to "is it working?": a client that cannot
// reach its broker is indistinguishable from an idle one until these are read.
// Every one of these counts since start() and only ever goes up, so a message
// that waited on the offline queue and then went out is counted in both
// publishQueued and published. The difference between them is not the length of
// the queue; it is how many messages have ever had to wait.
struct Stats {
    std::uint64_t published;        // handed to the connection
    std::uint64_t publishQueued;    // had to wait on the offline queue
    std::uint64_t publishDropped;   // no connection and no room: lost
    std::uint64_t received;         // arrived from the broker
    std::uint64_t receiveDropped;   // the incoming queue was full: lost
    std::uint64_t handlerErrors;    // a handler threw
    std::uint64_t connects;         // connections established, first one included
    std::uint64_t disconnects;      // connections lost, not counting stop()

    Stats()
        : published(0), publishQueued(0), publishDropped(0), received(0),
          receiveDropped(0), handlerErrors(0), connects(0), disconnects(0) {}
};

// How much a log line matters.
enum class LogLevel { Error, Warning, Info, Debug };

const char* toString(LogLevel level);

// Where the client's own log lines go.
//
// A library has no business choosing a logging framework, or printing to a
// stream the program did not ask about, so by default they go nowhere. A
// program that wants them hands over one function and gets them in its own
// format, with its own timestamps, in its own file.
//
// Called from several threads, so it has to be thread-safe. Never called with
// a payload in the message.
typedef std::function<void(LogLevel level, const std::string& message)> LogSink;

// The client, for the code that owns it - main(), or whatever wires the program
// together. Everything else should be handed a Publisher or a Subscriber.
class Client : public Publisher, public Subscriber {
public:
    // Begin connecting, in the background, and keep reconnecting until stop().
    //
    // Returns immediately. Does not throw because the broker is unreachable -
    // that is what the reconnect loop is for. Calling it twice does nothing the
    // second time.
    virtual void start() = 0;

    // Say goodbye properly and come to a halt.
    //
    // Publishes the will's `payload` as the offline status if one is
    // configured, disconnects, and runs the handlers of the messages that have
    // already arrived before it returns - so a handler is never called after
    // stop() has returned, and whatever it captured can then be destroyed.
    // Messages still on the offline queue are lost, and counted.
    //
    // Idempotent, and called by the destructor, so a program that exits by
    // dropping the client still leaves a correct status behind it.
    virtual void stop() = 0;

    // Whether a connection is up right now. True is already out of date when it
    // is returned; it is for a status page, not for deciding whether to
    // publish. Publish, and look at what it returns.
    //
    // This can be true a moment before waitUntilConnected() returns: the socket
    // comes up first and the subscriptions go out just after.
    virtual bool isConnected() const = 0;

    // Wait for a connection that is fit to use, up to `timeout`. Returns true
    // if there is one.
    //
    // It waits for more than the socket: it returns once the subscriptions have
    // also been sent on that connection. They travel over the same connection,
    // so the broker handles them in order, which is what lets a program
    // subscribe to a topic, wait here, publish to that topic, and still receive
    // its own message. Returning as soon as the socket was up would let the
    // first message overtake the subscription that was meant to catch it.
    //
    // Nothing in the library needs this - publishing and subscribing both work
    // before the first connection. It is for the program that would rather fail
    // to start than run without a broker, for the one that wants its own
    // messages, and for tests.
    virtual bool waitUntilConnected(std::chrono::milliseconds timeout) = 0;

    // Wait until nothing is left on the offline queue, up to `timeout`.
    // Returns true when the queue is empty.
    //
    // This is what a program that publishes and then exits needs, because
    // publish() does not wait and stop() does not either: without it, a message
    // published in the moment before the first connection came up would be
    // counted as lost on the way out and never sent. A one-shot publisher
    // publishes, drains, and stops.
    //
    // Empty means handed to the broker, not acknowledged by it. With QoS
    // AtLeastOnce or higher there is still an acknowledgement in flight when
    // this returns; libmosquitto sends what it has before the disconnect, which
    // is what stop() waits for.
    //
    // Always true at once when the queue is empty, which includes the case of
    // Config::offlineQueueSize being 0: there is then no queue for anything to
    // wait on. False at once, rather than after the timeout, when the queue is
    // not empty and the client is not running - nothing would ever send them.
    virtual bool waitUntilDrained(std::chrono::milliseconds timeout) = 0;

    virtual Stats stats() const = 0;

    // "libmosquitto/2.0.18", for the line a program logs when it starts.
    virtual std::string backendName() const = 0;

    // Where the client's log lines go. Set it before start() to see the first
    // connection attempt. Passing an empty sink turns logging off again.
    virtual void setLogSink(LogSink sink) = 0;
};

// A client that talks to the broker in `config` through the MQTT library this
// build was made with.
//
// Throws Error(ErrorKind::Config) for settings that cannot work, and
// ErrorKind::Unsupported when the settings ask for something the library
// underneath was not built with - TLS, usually. Does not touch the network:
// nothing happens until start().
std::unique_ptr<Client> makeClient(const Config& config);

}  // namespace mqttw

#endif  // MQTTW_CLIENT_HPP
