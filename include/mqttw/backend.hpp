// mqttw - the seam the MQTT library sits behind.
//
// An application does not need this header. It is here for two reasons.
//
// The first is that it keeps the library honest. Everything above this line -
// the reconnect loop with its backoff, the subscription book that survives a
// reconnect, the queue, the dispatcher thread, the counters, the online and
// offline status - is plain C++ with no MQTT library in it, and is tested
// without a broker and without a socket. Everything that knows what
// libmosquitto is lives in one directory below it, behind these six calls.
//
// The second is that it is useful to the application's own tests. A Backend of
// twenty lines that records what was published, and hands back whatever the
// test wants to arrive, turns a test that needed a broker, a port and a wait
// into one that runs in a millisecond:
//
//   std::unique_ptr<FakeBackend> fake(new FakeBackend);
//   FakeBackend* control = fake.get();
//   std::unique_ptr<mqttw::Client> client =
//       mqttw::makeClient(config, std::move(fake));
//
//   client->start();
//   control->completeConnect();
//   control->deliver("stock/42/count", "17");
//
// A Backend is only ever driven by the Client that owns it, from one thread at
// a time for the connection calls, and from any thread for publish(): it does
// not have to be reentrant, but publish() has to be thread-safe.
//
// https://github.com/elampros/app-mosquitto-mqtt-cxx

#ifndef MQTTW_BACKEND_HPP
#define MQTTW_BACKEND_HPP

#include "mqttw/client.hpp"
#include "mqttw/config.hpp"
#include "mqttw/types.hpp"

#include <memory>
#include <string>

namespace mqttw {

// What a backend calls a message it has taken, so that it can say later that
// the message is done with. 0 means there is nothing to wait for.
//
// MQTT's own packet identifier is what this is in practice, and MQTT reuses
// those as they are retired, so an id is only meaningful until the backend
// reports it complete.
typedef int MessageId;

// What a backend tells the client about.
//
// Implemented by the client, called by the backend from whichever thread the
// MQTT library happens to use. None of these calls does any work worth
// mentioning: they change a flag or add to a queue and wake a thread up, and
// they never call back into the backend - so a backend may call them from
// inside its own callbacks without having to wonder what it is holding.
class BackendEvents {
public:
    virtual ~BackendEvents() {}

    // A connection is up. `sessionPresent` is the broker saying it still had
    // the session from last time, which it can only do when
    // Config::cleanSession is false.
    virtual void onConnected(bool sessionPresent) = 0;

    // The attempt that connect() started did not get there. `why` is for the
    // log: the broker's refusal ("not authorised"), or the transport's
    // complaint ("connection refused").
    virtual void onConnectFailed(const std::string& why) = 0;

    // A connection that was up is gone. `requested` is true when it went
    // because disconnect() was called, which is the only case that is not a
    // reason to reconnect.
    virtual void onDisconnected(bool requested, const std::string& why) = 0;

    // A message arrived.
    virtual void onMessage(const Message& message) = 0;

    // A message the client published is finished with: written out, for QoS
    // AtMostOnce, and acknowledged by the broker for the other two.
    //
    // This is what makes waitUntilDrained() mean something, and so what lets a
    // program publish and then exit without losing the message. A backend that
    // cannot tell must hand out an id of 0 from publish() and never call this.
    virtual void onPublishComplete(MessageId id) = 0;

    // Something the MQTT library wanted to say. Goes to the client's LogSink
    // with the rest, so a program has one place to look.
    virtual void onBackendLog(LogLevel level, const std::string& message) = 0;
};

// One MQTT library, reduced to what the client needs of it.
//
// Nothing here blocks on the network. connect() starts an attempt and says
// whether it started; the answer comes back as an event. The three message
// calls return false when the library would not take the request, and the
// client turns that into a counter - never into an exception, because by then
// the program has already handed over its message and moved on.
class Backend {
public:
    virtual ~Backend() {}

    // "libmosquitto/2.0.18", or "fake" in a test.
    virtual std::string name() const = 0;

    // Get ready: create whatever the library needs, apply the settings, and
    // start reading the socket. Does not connect.
    //
    // `events` outlives the backend - the client owns both and closes this one
    // first. Throws Error(ErrorKind::Unsupported) when the settings ask for
    // something this library was not built with, and ErrorKind::Backend when it
    // refuses them.
    virtual void open(BackendEvents& events) = 0;

    // Stop reading the socket and let everything go. After it returns, no
    // event is delivered. Called once, and never while a call is in flight.
    virtual void close() = 0;

    // Start one connection attempt. Returns false when it could not even be
    // started - a name that does not resolve, usually - in which case no event
    // follows and the client waits and tries again. True means exactly one of
    // onConnected() or onConnectFailed() will arrive.
    virtual bool connect() = 0;

    // Disconnect on purpose. Results in onDisconnected(true, ...).
    virtual void disconnect() = 0;

    // Send a message now. The topic has already been checked.
    //
    // `assignedId`, when it is not null, is set to an id that a later
    // onPublishComplete() will carry, or to 0 when this backend cannot say when
    // the message is done with.
    virtual bool publish(const std::string& topic, const std::string& payload, QoS qos,
                         bool retain, MessageId* assignedId) = 0;

    // Ask the broker for a filter, or give it back. Called on every connect for
    // every live subscription, so it has to tolerate being asked twice for the
    // same filter - MQTT does.
    virtual bool subscribe(const std::string& filter, QoS qos) = 0;
    virtual bool unsubscribe(const std::string& filter) = 0;
};

// A backend that speaks to the broker through libmosquitto.
//
// Throws Error(ErrorKind::Unsupported) when `config` asks for TLS and the
// libmosquitto this was built against has none.
std::unique_ptr<Backend> makeMosquittoBackend(const Config& config);

// A client that uses the backend it is given instead of making its own. Takes
// ownership of it; closes it in stop().
std::unique_ptr<Client> makeClient(const Config& config, std::unique_ptr<Backend> backend);

}  // namespace mqttw

#endif  // MQTTW_BACKEND_HPP
