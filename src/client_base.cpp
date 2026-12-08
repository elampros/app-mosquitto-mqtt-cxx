#include "client_base.hpp"

#include "mqttw/error.hpp"
#include "mqttw/topic.hpp"

#include <sstream>
#include <utility>

namespace mqttw {
namespace detail {
namespace {

// Say something about a dropped message once in a while rather than once per
// message: a broker that has been down for an hour would otherwise fill the log
// with the same line and bury whatever else happened.
bool worthLogging(std::uint64_t count) {
    return count == 1 || count % 1000 == 0;
}

// How long stop() gives the messages it has already handed over to finish
// going out. Long enough for a QoS ExactlyOnce handshake over a working
// connection, short enough that a program that is shutting down does not
// appear to have hung. A program that wants a guarantee rather than a courtesy
// calls waitUntilDrained() with a timeout of its own choosing first.
const std::chrono::milliseconds kStopFlushTimeout(2000);

}  // namespace

ClientBase::ClientBase(const Config& config, std::unique_ptr<Backend> backend)
    : config_(config),
      backend_(std::move(backend)),
      running_(false),
      stopped_(false),
      stopping_(false),
      connected_(false),
      ready_(false),
      attemptInFlight_(false),
      justConnected_(false),
      nextAttemptAt_(Clock::now()),
      backoff_(config.reconnectMinDelay),
      nextSubscriptionId_(1),
      draining_(0) {}

ClientBase::~ClientBase() {
    // A program that exits by letting the client go still leaves a correct
    // status behind it. Nothing may escape a destructor.
    try {
        stop();
    } catch (...) {
    }
}

// ---------------------------------------------------------------------------
//  lifecycle
// ---------------------------------------------------------------------------

void ClientBase::start() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (stopped_) {
            throw Error(ErrorKind::State,
                        "this client has been stopped; make a new one rather than "
                        "starting it again");
        }
        if (running_) return;
        running_ = true;
        stopping_ = false;
        nextAttemptAt_ = Clock::now();
        backoff_ = config_.reconnectMinDelay;
    }

    log(LogLevel::Info, "connecting to " + config_.describe());

    try {
        backend_->open(*this);
    } catch (...) {
        std::lock_guard<std::mutex> lock(mutex_);
        running_ = false;
        throw;
    }

    supervisor_ = std::thread(&ClientBase::supervisorLoop, this);
    dispatcher_ = std::thread(&ClientBase::dispatcherLoop, this);
}

void ClientBase::stop() {
    bool wasConnected = false;
    Optional<LastWill> will;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!running_) {
            stopped_ = true;
            return;
        }
        running_ = false;
        stopping_ = true;
        wasConnected = connected_;
        will = config_.will;
    }
    supervisorWake_.notify_all();
    dispatcherWake_.notify_all();
    connectedWake_.notify_all();
    drainedWake_.notify_all();

    // The supervisor is the only other thread that drives the connection, so
    // waiting for it first means the goodbye below has the backend to itself.
    if (supervisor_.joinable()) supervisor_.join();

    // A clean disconnect deliberately does not fire the broker's will, so the
    // offline status is ours to publish, and this is the last moment there is a
    // connection to publish it on.
    if (wasConnected && will.hasValue()) {
        const LastWill& lastWill = will.value();
        MessageId statusId = 0;
        if (backend_->publish(lastWill.topic, lastWill.payload, lastWill.qos,
                              lastWill.retain, &statusId)) {
            std::lock_guard<std::mutex> lock(mutex_);
            noteInFlightLocked(statusId);
        } else {
            log(LogLevel::Warning,
                "could not publish the offline status to \"" + lastWill.topic +
                    "\"; the broker will publish the will instead");
        }
    }

    // Disconnecting with a message half sent loses it, and MQTT discards an
    // unfinished QoS ExactlyOnce handshake outright, so give what is in flight
    // a moment - a bounded one, because stop() has to return. A program that
    // needs more than this calls waitUntilDrained() before it stops.
    if (wasConnected) waitForInFlight(kStopFlushTimeout);

    backend_->disconnect();

    // The dispatcher drains what has already arrived before it returns, so no
    // handler runs after stop() does.
    dispatcherWake_.notify_all();
    if (dispatcher_.joinable()) dispatcher_.join();

    backend_->close();

    std::uint64_t lost = 0;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        lost = static_cast<std::uint64_t>(offline_.size());
        stats_.publishDropped += lost;
        offline_.clear();
        connected_ = false;
        ready_ = false;
        stopped_ = true;
    }
    if (lost != 0) {
        std::ostringstream message;
        message << "stopped with " << lost
                << " message(s) still waiting for a broker; they are lost";
        log(LogLevel::Warning, message.str());
    }
    log(LogLevel::Info, "stopped");
}

bool ClientBase::isConnected() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return connected_;
}

bool ClientBase::waitUntilConnected(std::chrono::milliseconds timeout) {
    std::unique_lock<std::mutex> lock(mutex_);
    if (ready_) return true;
    if (!running_) return false;
    connectedWake_.wait_for(lock, timeout, [this] { return ready_ || !running_; });
    return ready_;
}

bool ClientBase::drainedLocked() const {
    return offline_.empty() && draining_ == 0 && inflight_.empty();
}

bool ClientBase::waitUntilDrained(std::chrono::milliseconds timeout) {
    std::unique_lock<std::mutex> lock(mutex_);

    if (drainedLocked()) return true;
    // Nothing is going to finish these: there is no supervisor to do it.
    if (!running_) return false;

    drainedWake_.wait_for(lock, timeout,
                          [this] { return drainedLocked() || !running_; });
    return drainedLocked();
}

void ClientBase::noteInFlightLocked(MessageId id) {
    if (id == 0) return;  // the backend cannot say when this one is done

    const std::set<MessageId>::iterator early = completedEarly_.find(id);
    if (early != completedEarly_.end()) {
        completedEarly_.erase(early);
        return;
    }
    inflight_.insert(id);
}

void ClientBase::waitForInFlight(std::chrono::milliseconds timeout) {
    std::unique_lock<std::mutex> lock(mutex_);
    if (inflight_.empty()) return;
    drainedWake_.wait_for(lock, timeout, [this] { return inflight_.empty(); });
}

void ClientBase::onPublishComplete(MessageId id) {
    if (id == 0) return;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (inflight_.erase(id) == 0) completedEarly_.insert(id);
    }
    drainedWake_.notify_all();
}

Stats ClientBase::stats() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return stats_;
}

std::string ClientBase::backendName() const { return backend_->name(); }

void ClientBase::setLogSink(LogSink sink) {
    std::lock_guard<std::mutex> lock(logMutex_);
    logSink_ = sink;
}

void ClientBase::log(LogLevel level, const std::string& message) const {
    LogSink sink;
    {
        std::lock_guard<std::mutex> lock(logMutex_);
        sink = logSink_;
    }
    if (!sink) return;
    // Outside both mutexes: a sink is the program's code, and what it does with
    // the line is not this library's business.
    try {
        sink(level, message);
    } catch (...) {
    }
}

void ClientBase::requireRunningLocked(const char* what) const {
    if (running_) return;
    throw Error(ErrorKind::State, std::string(what) +
                                      " was called on a client that is not running; "
                                      "call start() first");
}

// ---------------------------------------------------------------------------
//  publishing
// ---------------------------------------------------------------------------

bool ClientBase::doPublish(const std::string& topic, const std::string& payload,
                           const PublishOptions& options) {
    topic::requireValidName(topic);

    if (payload.size() > config_.maxPayloadBytes) {
        std::ostringstream message;
        message << "the payload for \"" << topic << "\" is " << payload.size()
                << " bytes, over the " << config_.maxPayloadBytes
                << " of Config::maxPayloadBytes";
        throw Error(ErrorKind::Payload, message.str());
    }

    const QoS qos = options.qos.valueOr(config_.qos);
    const bool retain = options.retain.valueOr(config_.retain);

    bool connectedNow = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        requireRunningLocked("publish()");
        connectedNow = connected_;
    }

    MessageId assignedId = 0;
    if (connectedNow && backend_->publish(topic, payload, qos, retain, &assignedId)) {
        std::lock_guard<std::mutex> lock(mutex_);
        ++stats_.published;
        noteInFlightLocked(assignedId);
        return true;
    }

    // No connection, or the library would not take it. Either keep it for when
    // there is one, or say plainly that it is gone.
    std::uint64_t dropped = 0;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (offline_.size() < config_.offlineQueueSize) {
            Pending pending;
            pending.topic = topic;
            pending.payload = payload;
            pending.qos = qos;
            pending.retain = retain;
            offline_.push_back(pending);
            ++stats_.publishQueued;
            return true;
        }
        ++stats_.publishDropped;
        dropped = stats_.publishDropped;
    }

    if (worthLogging(dropped)) {
        std::ostringstream message;
        message << "dropped a message for \"" << topic << "\" (" << dropped
                << " dropped in all): ";
        message << (config_.offlineQueueSize == 0
                        ? "there is no connection and Config::offlineQueueSize is 0"
                        : "there is no connection and the offline queue is full");
        log(LogLevel::Warning, message.str());
    }
    return false;
}

// ---------------------------------------------------------------------------
//  subscribing
// ---------------------------------------------------------------------------

SubscriptionId ClientBase::doSubscribe(const std::string& filter, MessageHandler handler,
                                       Optional<QoS> qos) {
    topic::requireValidFilter(filter);
    if (!handler) {
        throw Error(ErrorKind::Config,
                    "subscribe(\"" + filter + "\") was given no handler, so nothing "
                    "would ever be done with its messages");
    }

    const QoS effectiveQos = qos.valueOr(config_.qos);

    SubscriptionId id = 0;
    bool connectedNow = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (stopped_) {
            throw Error(ErrorKind::State,
                        "subscribe() was called on a client that has been stopped");
        }
        id = nextSubscriptionId_++;
        Subscription subscription;
        subscription.filter = filter;
        subscription.handler = handler;
        subscription.qos = effectiveQos;
        subscriptions_[id] = subscription;
        connectedNow = connected_;
    }

    // Before start(), and whenever the broker is away, the filter is only
    // written down; afterConnect() is what asks the broker for it.
    if (connectedNow && !backend_->subscribe(filter, effectiveQos)) {
        log(LogLevel::Warning, "the broker would not take the filter \"" + filter +
                                   "\" now; it will be asked again on the next connect");
    }
    return id;
}

void ClientBase::doUnsubscribe(SubscriptionId id) {
    std::string filter;
    bool stillWanted = false;
    bool connectedNow = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        std::map<SubscriptionId, Subscription>::iterator found = subscriptions_.find(id);
        if (found == subscriptions_.end()) return;
        filter = found->second.filter;
        subscriptions_.erase(found);

        for (std::map<SubscriptionId, Subscription>::const_iterator it =
                 subscriptions_.begin();
             it != subscriptions_.end(); ++it) {
            if (it->second.filter == filter) {
                stillWanted = true;
                break;
            }
        }
        connectedNow = connected_;
    }

    // Another subscription may be using the same filter, and the broker knows
    // nothing of our ids: giving it back would silence that one too.
    if (connectedNow && !stillWanted) backend_->unsubscribe(filter);
}

// ---------------------------------------------------------------------------
//  what the backend tells us
// ---------------------------------------------------------------------------

void ClientBase::onConnected(bool sessionPresent) {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        connected_ = true;
        ready_ = false;  // not until afterConnect() has had its turn
        attemptInFlight_ = false;
        justConnected_ = true;
        backoff_ = config_.reconnectMinDelay;
        ++stats_.connects;
    }
    supervisorWake_.notify_all();
    connectedWake_.notify_all();

    log(LogLevel::Info, sessionPresent
                            ? "connected; the broker still had our session"
                            : "connected");
}

void ClientBase::onConnectFailed(const std::string& why) {
    std::chrono::milliseconds delay(0);
    {
        std::lock_guard<std::mutex> lock(mutex_);
        connected_ = false;
        ready_ = false;
        attemptInFlight_ = false;
        scheduleRetryLocked();
        delay = backoff_;
    }
    supervisorWake_.notify_all();

    std::ostringstream message;
    message << "could not connect to " << config_.host << ": " << why << "; trying again";
    log(LogLevel::Warning, message.str());
    (void)delay;
}

void ClientBase::onDisconnected(bool requested, const std::string& why) {
    bool wasConnected = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        wasConnected = connected_;
        connected_ = false;
        ready_ = false;
        attemptInFlight_ = false;
        justConnected_ = false;
        if (!requested) {
            if (wasConnected) ++stats_.disconnects;
            scheduleRetryLocked();
        }
        // Nothing in flight can be acknowledged now: the acknowledgement would
        // have come over the connection that has just gone. Leaving the book
        // full would make waitUntilDrained() wait for something that can never
        // arrive.
        inflight_.clear();
        completedEarly_.clear();
    }
    supervisorWake_.notify_all();
    connectedWake_.notify_all();
    drainedWake_.notify_all();

    if (!requested) {
        log(LogLevel::Warning, "the connection to " + config_.host + " is gone (" + why +
                                   "); trying again");
    }
}

void ClientBase::onMessage(const Message& message) {
    std::uint64_t dropped = 0;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        ++stats_.received;
        if (incoming_.size() >= config_.incomingQueueSize) {
            ++stats_.receiveDropped;
            dropped = stats_.receiveDropped;
        } else {
            incoming_.push_back(message);
        }
    }

    if (dropped != 0) {
        if (worthLogging(dropped)) {
            std::ostringstream text;
            text << "the incoming queue is full at " << config_.incomingQueueSize
                 << " messages, so one for \"" << message.topic << "\" was dropped ("
                 << dropped << " dropped in all); the handlers cannot keep up";
            log(LogLevel::Warning, text.str());
        }
        return;
    }
    dispatcherWake_.notify_one();
}

void ClientBase::onBackendLog(LogLevel level, const std::string& message) {
    log(level, message);
}

// ---------------------------------------------------------------------------
//  the supervisor: one connection attempt at a time, and the backoff
// ---------------------------------------------------------------------------

void ClientBase::scheduleRetryLocked() {
    nextAttemptAt_ = Clock::now() + backoff_;

    std::chrono::milliseconds doubled = backoff_ * 2;
    backoff_ = (doubled > config_.reconnectMaxDelay) ? config_.reconnectMaxDelay : doubled;
}

void ClientBase::supervisorLoop() {
    std::unique_lock<std::mutex> lock(mutex_);
    for (;;) {
        if (stopping_) return;

        if (justConnected_) {
            justConnected_ = false;
            lock.unlock();
            afterConnect();
            lock.lock();
            continue;
        }

        if (!connected_ && !attemptInFlight_) {
            const Clock::time_point now = Clock::now();
            if (now < nextAttemptAt_) {
                supervisorWake_.wait_until(lock, nextAttemptAt_);
                continue;
            }

            attemptInFlight_ = true;
            attemptStartedAt_ = now;
            lock.unlock();

            const bool started = backend_->connect();

            lock.lock();
            if (!started) {
                // Nothing was even attempted, so no event is coming: the wait
                // is ours to arrange.
                attemptInFlight_ = false;
                scheduleRetryLocked();
            }
            continue;
        }

        if (attemptInFlight_) {
            // An attempt that is answered neither way is the one case that
            // could stop the loop for good, so it is given a deadline like
            // everything else.
            const Clock::time_point deadline = attemptStartedAt_ + config_.connectTimeout;
            if (Clock::now() < deadline) {
                supervisorWake_.wait_until(lock, deadline);
                continue;
            }
            attemptInFlight_ = false;
            scheduleRetryLocked();
            lock.unlock();
            {
                std::ostringstream message;
                message << "the connection attempt to " << config_.host
                        << " was not answered within " << config_.connectTimeout.count()
                        << " ms; trying again";
                log(LogLevel::Warning, message.str());
            }
            lock.lock();
            continue;
        }

        // Connected: nothing to do until an event says otherwise.
        supervisorWake_.wait(lock);
    }
}

void ClientBase::afterConnect() {
    std::map<std::string, QoS> filters;
    Optional<LastWill> will;
    std::deque<Pending> pending;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (stopping_) return;

        // Two subscriptions may share a filter with different QoS; the broker
        // only knows the filter, so it has to be asked for the higher of them.
        for (std::map<SubscriptionId, Subscription>::const_iterator it =
                 subscriptions_.begin();
             it != subscriptions_.end(); ++it) {
            std::map<std::string, QoS>::iterator found = filters.find(it->second.filter);
            if (found == filters.end()) {
                filters.insert(std::make_pair(it->second.filter, it->second.qos));
            } else if (toInt(it->second.qos) > toInt(found->second)) {
                found->second = it->second.qos;
            }
        }
        will = config_.will;
        pending.swap(offline_);
        draining_ = pending.size();
    }

    // The subscriptions go first, and before this call returns, so that nothing
    // the program publishes once waitUntilConnected() has let it go can reach
    // the broker ahead of them. They travel over one connection, so the broker
    // handles them in the order they were sent, and a program may subscribe to
    // a topic and then publish to it without losing the first message.
    for (std::map<std::string, QoS>::const_iterator it = filters.begin();
         it != filters.end(); ++it) {
        if (!backend_->subscribe(it->first, it->second)) {
            log(LogLevel::Warning,
                "the broker would not take the filter \"" + it->first + "\"");
        }
    }

    if (will.hasValue() && will.value().onlinePayload.hasValue() && !isStopping()) {
        // A stop() that races with this connect must win: otherwise the status
        // topic would be left saying "online" by a program that has gone.
        const LastWill& lastWill = will.value();
        MessageId statusId = 0;
        if (backend_->publish(lastWill.topic, lastWill.onlinePayload.value(),
                              lastWill.qos, lastWill.retain, &statusId)) {
            std::lock_guard<std::mutex> lock(mutex_);
            noteInFlightLocked(statusId);
        }
    }

    if (!pending.empty()) flushOfflineQueue(pending);

    // Only now is the connection fit to be called up: everything that had to
    // be said on it has been said.
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (stopping_) return;
        ready_ = true;
    }
    connectedWake_.notify_all();
}

bool ClientBase::isStopping() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return stopping_;
}

void ClientBase::flushOfflineQueue(const std::deque<Pending>& pending) {
    std::size_t sent = 0;
    std::vector<MessageId> sentIds;
    for (std::deque<Pending>::const_iterator it = pending.begin(); it != pending.end();
         ++it) {
        MessageId assignedId = 0;
        if (!backend_->publish(it->topic, it->payload, it->qos, it->retain, &assignedId)) {
            break;
        }
        sentIds.push_back(assignedId);
        ++sent;
    }

    std::size_t requeued = 0;
    std::size_t lost = 0;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        stats_.published += static_cast<std::uint64_t>(sent);
        draining_ = 0;
        for (std::size_t i = 0; i < sentIds.size(); ++i) noteInFlightLocked(sentIds[i]);

        // Whatever did not go out keeps its place at the head of the queue,
        // ahead of anything published since, as far as there is room for it.
        for (std::size_t i = pending.size(); i > sent; --i) {
            if (offline_.size() < config_.offlineQueueSize) {
                offline_.push_front(pending[i - 1]);
                ++requeued;
            } else {
                ++lost;
                ++stats_.publishDropped;
            }
        }
    }
    drainedWake_.notify_all();

    std::ostringstream message;
    message << "sent " << sent << " message(s) that were waiting for a broker";
    if (requeued != 0) message << ", kept " << requeued << " for the next connection";
    if (lost != 0) message << ", dropped " << lost << " for want of room";
    log(LogLevel::Info, message.str());
}

// ---------------------------------------------------------------------------
//  the dispatcher: the handlers, one message at a time, on this thread only
// ---------------------------------------------------------------------------

void ClientBase::dispatcherLoop() {
    for (;;) {
        Message message;
        std::vector<MessageHandler> handlers;
        {
            std::unique_lock<std::mutex> lock(mutex_);
            while (incoming_.empty() && !stopping_) dispatcherWake_.wait(lock);

            // On the way out, what has already arrived is still delivered: that
            // is what lets stop() promise that no handler runs after it
            // returns, so a handler may capture something stop() destroys.
            if (incoming_.empty()) return;

            message = incoming_.front();
            incoming_.pop_front();

            for (std::map<SubscriptionId, Subscription>::const_iterator it =
                     subscriptions_.begin();
                 it != subscriptions_.end(); ++it) {
                if (topic::matches(it->second.filter, message.topic)) {
                    handlers.push_back(it->second.handler);
                }
            }
        }

        for (std::size_t i = 0; i < handlers.size(); ++i) {
            try {
                handlers[i](message);
            } catch (const std::exception& error) {
                {
                    std::lock_guard<std::mutex> lock(mutex_);
                    ++stats_.handlerErrors;
                }
                log(LogLevel::Error, "a handler for \"" + message.topic +
                                         "\" threw: " + error.what());
            } catch (...) {
                {
                    std::lock_guard<std::mutex> lock(mutex_);
                    ++stats_.handlerErrors;
                }
                log(LogLevel::Error,
                    "a handler for \"" + message.topic + "\" threw something that is "
                    "not a std::exception");
            }
        }
    }
}

}  // namespace detail

std::unique_ptr<Client> makeClient(const Config& config, std::unique_ptr<Backend> backend) {
    if (!backend) {
        throw Error(ErrorKind::Config, "makeClient() was given no backend");
    }
    config.validate();
    return std::unique_ptr<Client>(new detail::ClientBase(config, std::move(backend)));
}

}  // namespace mqttw
