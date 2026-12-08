// mqttw - the client, with no MQTT library in it.
//
// Everything that makes the library worth having is here: the reconnect loop
// and its backoff, the subscriptions that outlive a connection, the queue of
// messages waiting for their handlers, the queue of messages waiting for a
// broker, the online and offline status, the counters. None of it mentions
// libmosquitto, and all of it is tested against a Backend of a hundred lines
// instead of a broker.
//
// Threads, and what each is allowed to touch:
//
//   the caller's threads   publish(), subscribe(), unsubscribe(), stats()
//   the supervisor         every connection call into the backend: connect,
//                          the resubscribe after one succeeds, the online
//                          status, the flush of the offline queue
//   the dispatcher         the handlers, one message at a time
//   the backend's own      the five BackendEvents calls, which only ever
//                          change a flag or push onto a queue and wake
//                          somebody up
//
// One mutex covers the state; the three condition variables are what the
// threads wait on. The rule that keeps it deadlock-free: a call out of this
// class - into the backend, into a handler, into the log sink - never happens
// with the mutex held.

#ifndef MQTTW_CLIENT_BASE_HPP
#define MQTTW_CLIENT_BASE_HPP

#include "mqttw/backend.hpp"
#include "mqttw/client.hpp"
#include "mqttw/config.hpp"

#include <chrono>
#include <condition_variable>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>

namespace mqttw {
namespace detail {

class ClientBase : public Client, private BackendEvents {
public:
    ClientBase(const Config& config, std::unique_ptr<Backend> backend);
    ~ClientBase();

    ClientBase(const ClientBase&) = delete;
    ClientBase& operator=(const ClientBase&) = delete;

    void start();
    void stop();
    bool isConnected() const;
    bool waitUntilConnected(std::chrono::milliseconds timeout);
    bool waitUntilDrained(std::chrono::milliseconds timeout);
    Stats stats() const;
    std::string backendName() const;
    void setLogSink(LogSink sink);

protected:
    bool doPublish(const std::string& topic, const std::string& payload,
                   const PublishOptions& options);
    SubscriptionId doSubscribe(const std::string& filter, MessageHandler handler,
                               Optional<QoS> qos);
    void doUnsubscribe(SubscriptionId id);

private:
    typedef std::chrono::steady_clock Clock;

    struct Subscription {
        std::string filter;
        MessageHandler handler;
        QoS qos;
    };

    // A message that was published while there was no connection.
    struct Pending {
        std::string topic;
        std::string payload;
        QoS qos;
        bool retain;
    };

    // ---- BackendEvents ---------------------------------------------------
    void onConnected(bool sessionPresent);
    void onConnectFailed(const std::string& why);
    void onDisconnected(bool requested, const std::string& why);
    void onMessage(const Message& message);
    void onPublishComplete(MessageId id);
    void onBackendLog(LogLevel level, const std::string& message);

    // ---- the two threads -------------------------------------------------
    void supervisorLoop();
    void dispatcherLoop();

    // Everything the backend has to be told after a connection comes up:
    // the filters again, the online status, and whatever was published while
    // it was down. Runs on the supervisor, with nothing locked.
    void afterConnect();

    // The second half of afterConnect(), kept apart because it is the only part
    // with anything to decide. Runs on the supervisor, with nothing locked.
    void flushOfflineQueue(const std::deque<Pending>& pending);

    bool isStopping() const;

    // ---- helpers ---------------------------------------------------------

    // Both need the mutex held.
    void noteInFlightLocked(MessageId id);

    // Wait, up to `timeout`, for the backend to report everything in flight
    // complete. Takes the mutex itself.
    void waitForInFlight(std::chrono::milliseconds timeout);

    bool drainedLocked() const;
    void scheduleRetryLocked();
    void requireRunningLocked(const char* what) const;

    // Never called with the mutex held.
    void log(LogLevel level, const std::string& message) const;

    const Config config_;
    const std::unique_ptr<Backend> backend_;

    mutable std::mutex mutex_;
    std::condition_variable supervisorWake_;
    std::condition_variable dispatcherWake_;
    mutable std::condition_variable connectedWake_;
    mutable std::condition_variable drainedWake_;

    bool running_;           // start() has been called and stop() has not
    bool stopped_;           // stop() has finished; this client is spent
    bool stopping_;          // stop() is under way; the threads should wind up
    bool connected_;

    // A connection is up and everything that had to be sent on it - the
    // filters, the online status, whatever was queued - has been sent. What
    // waitUntilConnected() waits for, so that a program which subscribes,
    // waits, and then publishes cannot have its own first message overtake its
    // own subscription.
    bool ready_;
    bool attemptInFlight_;   // connect() was called and no event has come back
    bool justConnected_;     // afterConnect() still owes this connection its setup

    Clock::time_point nextAttemptAt_;
    Clock::time_point attemptStartedAt_;
    std::chrono::milliseconds backoff_;

    std::map<SubscriptionId, Subscription> subscriptions_;
    SubscriptionId nextSubscriptionId_;

    std::deque<Message> incoming_;
    std::deque<Pending> offline_;

    // Messages the supervisor has taken off offline_ and not yet handed over.
    // Without this, waitUntilDrained() would see an empty queue in the moment
    // between the two and report a message sent that is still in a local
    // variable.
    std::size_t draining_;

    // Messages handed to the backend that it has not reported complete. What
    // waitUntilDrained() is waiting for, and the reason a program can publish
    // at QoS ExactlyOnce and then exit without losing the message.
    std::set<MessageId> inflight_;

    // Messages the backend reported complete before publish() had got as far as
    // writing the id down - it may report from its own thread while we are
    // still on the caller's. Holding them here for the moment it takes keeps
    // waitUntilDrained() from waiting for something that is already done.
    std::set<MessageId> completedEarly_;

    Stats stats_;

    // Its own mutex, so that a log line can be written while the state is
    // locked by somebody else, and so that setLogSink() cannot deadlock.
    mutable std::mutex logMutex_;
    LogSink logSink_;

    std::thread supervisor_;
    std::thread dispatcher_;
};

}  // namespace detail
}  // namespace mqttw

#endif  // MQTTW_CLIENT_BASE_HPP
