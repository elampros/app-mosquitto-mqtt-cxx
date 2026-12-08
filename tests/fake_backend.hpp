// A Backend the test drives by hand.
//
// This is the thing the second seam exists for. With it, every one of the
// library's decisions - when to retry, what to do with a message published
// while the broker is away, which handler gets what, what the counters say -
// is tested in a millisecond, with no broker, no port and no waiting. The
// integration tests then only have to show that libmosquitto is wired up
// correctly, which is a much smaller claim.
//
// It is also the shape an application's own tests want, which is why Backend is
// a public header and not a private one.

#ifndef MQTTW_TESTS_FAKE_BACKEND_HPP
#define MQTTW_TESTS_FAKE_BACKEND_HPP

#include "mqttw/backend.hpp"

#include <chrono>
#include <condition_variable>
#include <mutex>
#include <string>
#include <vector>

namespace mqttw {
namespace testing {

class FakeBackend : public Backend {
public:
    struct Published {
        std::string topic;
        std::string payload;
        QoS qos;
        bool retain;
        MessageId id;
    };

    struct Subscribed {
        std::string filter;
        QoS qos;
    };

    FakeBackend()
        : events_(0),
          opened_(false),
          closed_(false),
          connectStarts_(true),
          publishWorks_(true),
          subscribeWorks_(true),
          publishCompletesAtOnce_(true),
          connectAttempts_(0),
          connected_(false),
          nextMessageId_(1) {}

    // ---- Backend ---------------------------------------------------------

    std::string name() const { return "fake"; }

    void open(BackendEvents& events) {
        std::lock_guard<std::mutex> lock(mutex_);
        events_ = &events;
        opened_ = true;
    }

    void close() {
        std::lock_guard<std::mutex> lock(mutex_);
        closed_ = true;
        events_ = 0;
        changed_.notify_all();
    }

    bool connect() {
        std::lock_guard<std::mutex> lock(mutex_);
        ++connectAttempts_;
        changed_.notify_all();
        return connectStarts_;
    }

    void disconnect() {
        BackendEvents* events = 0;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (!connected_) return;
            connected_ = false;
            events = events_;
        }
        if (events) events->onDisconnected(true, "the client asked to disconnect");
    }

    bool publish(const std::string& topic, const std::string& payload, QoS qos,
                 bool retain, MessageId* assignedId) {
        if (assignedId) *assignedId = 0;

        BackendEvents* events = 0;
        MessageId id = 0;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (!publishWorks_ || !connected_) return false;

            id = nextMessageId_++;
            Published message;
            message.topic = topic;
            message.payload = payload;
            message.qos = qos;
            message.retain = retain;
            message.id = id;
            published_.push_back(message);
            if (publishCompletesAtOnce_) events = events_;
            changed_.notify_all();
        }

        if (assignedId) *assignedId = id;

        // A real broker answers later, and on another thread. Doing it here,
        // before publish() has even returned, is the awkward order on purpose:
        // the client has to cope with being told a message is done before it
        // has written down that the message exists.
        if (events) events->onPublishComplete(id);
        return true;
    }

    bool subscribe(const std::string& filter, QoS qos) {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!subscribeWorks_) return false;
        Subscribed subscription;
        subscription.filter = filter;
        subscription.qos = qos;
        subscribed_.push_back(subscription);
        changed_.notify_all();
        return true;
    }

    bool unsubscribe(const std::string& filter) {
        std::lock_guard<std::mutex> lock(mutex_);
        unsubscribed_.push_back(filter);
        changed_.notify_all();
        return true;
    }

    // ---- what the test makes happen --------------------------------------

    // The broker accepted the attempt that is in flight.
    void completeConnect(bool sessionPresent = false) {
        BackendEvents* events = 0;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            connected_ = true;
            events = events_;
        }
        if (events) events->onConnected(sessionPresent);
    }

    // The attempt did not get there.
    void failConnect(const std::string& why = "connection refused") {
        BackendEvents* events = 0;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            connected_ = false;
            events = events_;
        }
        if (events) events->onConnectFailed(why);
    }

    // A connection that was up has gone, without being asked to.
    void dropConnection(const std::string& why = "the broker went away") {
        BackendEvents* events = 0;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (!connected_) return;
            connected_ = false;
            events = events_;
        }
        if (events) events->onDisconnected(false, why);
    }

    // Say that a message the client published is finished with. For a test
    // that turned setPublishCompletesAtOnce off.
    void completePublish(MessageId id) {
        BackendEvents* events = 0;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            events = events_;
        }
        if (events) events->onPublishComplete(id);
    }

    // A message arrives from the broker.
    void deliver(const std::string& topic, const std::string& payload,
                 QoS qos = QoS::AtMostOnce, bool retained = false) {
        BackendEvents* events = 0;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            events = events_;
        }
        if (!events) return;
        Message message;
        message.topic = topic;
        message.payload = payload;
        message.qos = qos;
        message.retained = retained;
        events->onMessage(message);
    }

    // ---- what the test looks at ------------------------------------------

    std::vector<Published> published() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return published_;
    }

    std::vector<Subscribed> subscribed() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return subscribed_;
    }

    std::vector<std::string> unsubscribed() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return unsubscribed_;
    }

    int connectAttempts() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return connectAttempts_;
    }

    bool isOpened() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return opened_;
    }

    bool isClosed() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return closed_;
    }

    // ---- what the test sets up -------------------------------------------

    // false: connect() reports that it could not even start an attempt, so no
    // event follows and the client has to arrange its own retry.
    void setConnectStarts(bool value) {
        std::lock_guard<std::mutex> lock(mutex_);
        connectStarts_ = value;
    }

    void setPublishWorks(bool value) {
        std::lock_guard<std::mutex> lock(mutex_);
        publishWorks_ = value;
    }

    void setSubscribeWorks(bool value) {
        std::lock_guard<std::mutex> lock(mutex_);
        subscribeWorks_ = value;
    }

    // false: a published message stays in flight until the test calls
    // completePublish(), which is what a QoS 1 or 2 message does while it waits
    // for the broker's acknowledgement.
    void setPublishCompletesAtOnce(bool value) {
        std::lock_guard<std::mutex> lock(mutex_);
        publishCompletesAtOnce_ = value;
    }

    // ---- waiting, instead of sleeping ------------------------------------

    bool waitForConnectAttempts(int count,
                                std::chrono::milliseconds timeout =
                                    std::chrono::milliseconds(2000)) const {
        return waitFor([this, count] { return connectAttempts_ >= count; }, timeout);
    }

    bool waitForPublished(std::size_t count,
                          std::chrono::milliseconds timeout =
                              std::chrono::milliseconds(2000)) const {
        return waitFor([this, count] { return published_.size() >= count; }, timeout);
    }

    bool waitForSubscribed(std::size_t count,
                           std::chrono::milliseconds timeout =
                               std::chrono::milliseconds(2000)) const {
        return waitFor([this, count] { return subscribed_.size() >= count; }, timeout);
    }

    bool waitForUnsubscribed(std::size_t count,
                             std::chrono::milliseconds timeout =
                                 std::chrono::milliseconds(2000)) const {
        return waitFor([this, count] { return unsubscribed_.size() >= count; }, timeout);
    }

private:
    template <typename Predicate>
    bool waitFor(Predicate predicate, std::chrono::milliseconds timeout) const {
        std::unique_lock<std::mutex> lock(mutex_);
        return changed_.wait_for(lock, timeout, predicate);
    }

    mutable std::mutex mutex_;
    mutable std::condition_variable changed_;

    BackendEvents* events_;
    bool opened_;
    bool closed_;
    bool connectStarts_;
    bool publishWorks_;
    bool subscribeWorks_;
    bool publishCompletesAtOnce_;
    int connectAttempts_;
    bool connected_;
    MessageId nextMessageId_;

    std::vector<Published> published_;
    std::vector<Subscribed> subscribed_;
    std::vector<std::string> unsubscribed_;
};

}  // namespace testing
}  // namespace mqttw

#endif  // MQTTW_TESTS_FAKE_BACKEND_HPP
