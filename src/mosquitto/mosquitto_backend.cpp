// mqttw - the one file in the library that knows what libmosquitto is.
//
// Nothing above it includes mosquitto.h, nothing above it links against it, and
// no mosquitto type appears in any header this library installs. That is the
// whole point of the project: an application written against mqttw/client.hpp
// cannot grow a dependency on libmosquitto by accident, because it is never
// shown one.
//
// Two things about libmosquitto shape what is here.
//
// The first is that mosquitto_loop_start() does not just run the socket; it
// runs mosquitto_loop_forever(), which reconnects on its own, with its own
// backoff. A library whose Config documents a reconnect policy cannot have a
// second, invisible one underneath, so this backend runs mosquitto_loop() in a
// thread of its own and owns nothing but the socket. The policy stays where it
// is written down and where it is tested.
//
// The second is that the connect call that goes with mosquitto_loop() is the
// blocking one. So connect() does not call it: it asks this backend's own
// thread to, and that thread is the only one that ever touches the connection.
// Everything the broker says then arrives on that same thread, in order, and
// there is no state here shared between threads except a flag and a pointer.

#include "mqttw/backend.hpp"

#include "library_guard.hpp"
#include "mqttw/error.hpp"
#include "mqttw/version.hpp"

#include <mosquitto.h>

#include <condition_variable>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>

#if !defined(LIBMOSQUITTO_VERSION_NUMBER) || LIBMOSQUITTO_VERSION_NUMBER < 1004000
#error "mqttw needs libmosquitto 1.4 or newer (CentOS 7: yum install mosquitto-devel from EPEL)"
#endif

namespace mqttw {
namespace {

// The verify flags OpenSSL uses, written out rather than included: pulling in
// openssl/ssl.h here would put it in the include path of every build of this
// file, for two integers.
const int kSslVerifyNone = 0;
const int kSslVerifyPeer = 1;

// How long mosquitto_loop() waits for something to happen before coming back to
// us. Short enough that close() does not have to wait long, long enough that an
// idle client costs nothing.
const int kLoopTimeoutMs = 100;

std::string describeReturnCode(int rc) {
    const char* text = mosquitto_strerror(rc);
    return text ? text : "an error libmosquitto did not name";
}

// What the broker said when it refused the connection. These are the CONNACK
// codes, which are not the same numbers as the MOSQ_ERR_* ones.
std::string describeConnackCode(int rc) {
#if LIBMOSQUITTO_VERSION_NUMBER >= 1005000
    const char* text = mosquitto_connack_string(rc);
    if (text) return text;
#endif
    switch (rc) {
        case 1: return "the broker does not speak this version of MQTT";
        case 2: return "the broker rejected the client id";
        case 3: return "the broker is up but not available";
        case 4: return "the username or password was wrong";
        case 5: return "not authorised";
        default: break;
    }
    std::ostringstream fallback;
    fallback << "the broker refused the connection with code " << rc;
    return fallback.str();
}

LogLevel levelOfMosquittoLog(int level) {
    switch (level) {
        case MOSQ_LOG_ERR:     return LogLevel::Error;
        case MOSQ_LOG_WARNING: return LogLevel::Warning;
        case MOSQ_LOG_NOTICE:  return LogLevel::Info;
        case MOSQ_LOG_INFO:    return LogLevel::Info;
        default:               return LogLevel::Debug;
    }
}

class MosquittoBackend : public Backend {
public:
    explicit MosquittoBackend(const Config& config)
        : config_(config),
          mosq_(0),
          events_(0),
          stopRequested_(false),
          connectRequested_(false),
          haveConnectedOnce_(false),
          connected_(false),
          attempting_(false) {}

    ~MosquittoBackend() { close(); }

    std::string name() const { return backendVersion(); }

    void open(BackendEvents& events) {
        events_ = &events;

        const char* clientId = config_.clientId.empty() ? 0 : config_.clientId.c_str();
        mosq_ = mosquitto_new(clientId, config_.cleanSession, this);
        if (!mosq_) {
            events_ = 0;
            throw Error(ErrorKind::Backend,
                        "mosquitto_new() failed; the client id may be unusable or the "
                        "process may be out of memory");
        }

        try {
            applyOptions();
        } catch (...) {
            mosquitto_destroy(mosq_);
            mosq_ = 0;
            events_ = 0;
            throw;
        }

#if LIBMOSQUITTO_VERSION_NUMBER >= 1005000
        mosquitto_connect_with_flags_callback_set(mosq_,
                                                  &MosquittoBackend::onConnectWithFlagsThunk);
#else
        // libmosquitto before 1.5 has no callback that carries the CONNACK
        // flags, so the broker's "I still had your session" cannot be read and
        // onConnected() is always told false. Nothing in the library acts on
        // it; it reaches the log and no further.
        mosquitto_connect_callback_set(mosq_, &MosquittoBackend::onConnectThunk);
#endif
        mosquitto_disconnect_callback_set(mosq_, &MosquittoBackend::onDisconnectThunk);
        mosquitto_message_callback_set(mosq_, &MosquittoBackend::onMessageThunk);
        mosquitto_publish_callback_set(mosq_, &MosquittoBackend::onPublishThunk);
        mosquitto_log_callback_set(mosq_, &MosquittoBackend::onLogThunk);

        // We call into libmosquitto from more than one thread - publish() from
        // the program's threads, the loop from ours - and this is how it is
        // told to take its own locks. mosquitto_loop_start() would do it for
        // us, but we do not use it; see the note at the top of this file.
        mosquitto_threaded_set(mosq_, true);

        loop_ = std::thread(&MosquittoBackend::loopThread, this);
    }

    void close() {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (stopRequested_ && !mosq_) return;
            stopRequested_ = true;
        }
        wake_.notify_all();

        // Nothing may touch the instance while the loop thread is in
        // mosquitto_loop(), so it goes first and the instance after it.
        if (loop_.joinable()) loop_.join();

        std::lock_guard<std::mutex> lock(apiMutex_);
        if (mosq_) {
            mosquitto_destroy(mosq_);
            mosq_ = 0;
        }
        events_ = 0;
    }

    bool connect() {
        std::lock_guard<std::mutex> lock(mutex_);
        if (stopRequested_ || !mosq_) return false;
        connectRequested_ = true;
        wake_.notify_all();
        return true;
    }

    void disconnect() {
        std::lock_guard<std::mutex> lock(apiMutex_);
        if (!mosq_) return;
        mosquitto_disconnect(mosq_);
    }

    bool publish(const std::string& topic, const std::string& payload, QoS qos,
                 bool retain, MessageId* assignedId) {
        if (assignedId) *assignedId = 0;

        std::lock_guard<std::mutex> lock(apiMutex_);
        if (!mosq_) return false;

        // libmosquitto numbers every message it takes, whatever the QoS, and
        // calls on_publish with that number when it is done with it: written
        // out for QoS AtMostOnce, acknowledged by the broker for the other two.
        // That is what the client waits for in waitUntilDrained(), and it is
        // the difference between a program that publishes and exits and one
        // that publishes and loses the message.
        int messageId = 0;
        const int rc = mosquitto_publish(mosq_, &messageId, topic.c_str(),
                                         static_cast<int>(payload.size()),
                                         payload.empty() ? 0 : payload.data(),
                                         toInt(qos), retain);
        if (rc != MOSQ_ERR_SUCCESS) return false;

        if (assignedId) *assignedId = messageId;
        return true;
    }

    bool subscribe(const std::string& filter, QoS qos) {
        std::lock_guard<std::mutex> lock(apiMutex_);
        if (!mosq_) return false;
        return mosquitto_subscribe(mosq_, 0, filter.c_str(), toInt(qos)) ==
               MOSQ_ERR_SUCCESS;
    }

    bool unsubscribe(const std::string& filter) {
        std::lock_guard<std::mutex> lock(apiMutex_);
        if (!mosq_) return false;
        return mosquitto_unsubscribe(mosq_, 0, filter.c_str()) == MOSQ_ERR_SUCCESS;
    }

private:
    // ---- the settings, applied once, before anything connects ------------

    void applyOptions() {
        if (!config_.username.empty()) {
            const int rc = mosquitto_username_pw_set(
                mosq_, config_.username.c_str(),
                config_.password.empty() ? 0 : config_.password.c_str());
            if (rc != MOSQ_ERR_SUCCESS) {
                throw Error(ErrorKind::Backend,
                            "libmosquitto would not take the username: " +
                                describeReturnCode(rc),
                            rc);
            }
        }

        if (config_.will.hasValue()) {
            const LastWill& will = config_.will.value();
            const int rc = mosquitto_will_set(
                mosq_, will.topic.c_str(), static_cast<int>(will.payload.size()),
                will.payload.empty() ? 0 : will.payload.data(), toInt(will.qos),
                will.retain);
            if (rc != MOSQ_ERR_SUCCESS) {
                throw Error(ErrorKind::Backend,
                            "libmosquitto would not take the will for \"" + will.topic +
                                "\": " + describeReturnCode(rc),
                            rc);
            }
        }

        if (config_.tls.enabled) applyTls();
    }

    void applyTls() {
        const TlsOptions& tls = config_.tls;

        if (!tls.keyPassword.empty()) {
            throw Error(ErrorKind::Unsupported,
                        "TlsOptions::keyPassword is not supported yet: libmosquitto "
                        "asks for the passphrase through a callback that carries no "
                        "way back to this client. Store the key without a passphrase, "
                        "with the file permissions to match");
        }

        if (tls.useSystemCaStore) {
#if LIBMOSQUITTO_VERSION_NUMBER >= 2000000
            // Before mosquitto_tls_set, which in 2.0 accepts no certificate
            // authority of its own only when this has been set.
            const int rc = mosquitto_int_option(mosq_, MOSQ_OPT_TLS_USE_OS_CERTS, 1);
            if (rc != MOSQ_ERR_SUCCESS) {
                throw Error(ErrorKind::Backend,
                            "libmosquitto would not use the system certificate store: " +
                                describeReturnCode(rc),
                            rc);
            }
#else
            throw Error(ErrorKind::Unsupported,
                        "TlsOptions::useSystemCaStore needs libmosquitto 2.0 or newer; "
                        "this one is older, so point TlsOptions::caFile at the "
                        "certificate authority instead");
#endif
        }

        const char* caFile = tls.caFile.empty() ? 0 : tls.caFile.c_str();
        const char* caPath = tls.caPath.empty() ? 0 : tls.caPath.c_str();
        const char* certFile = tls.certFile.empty() ? 0 : tls.certFile.c_str();
        const char* keyFile = tls.keyFile.empty() ? 0 : tls.keyFile.c_str();

        int rc = mosquitto_tls_set(mosq_, caFile, caPath, certFile, keyFile, 0);
        if (rc == MOSQ_ERR_NOT_SUPPORTED) {
            throw Error(ErrorKind::Unsupported,
                        "this libmosquitto was built without TLS, so it cannot make an "
                        "encrypted connection. Install a build with TLS, or turn "
                        "TlsOptions::enabled off and know that the traffic is in the "
                        "clear",
                        rc);
        }
        if (rc != MOSQ_ERR_SUCCESS) {
            throw Error(ErrorKind::Config,
                        "libmosquitto would not take the TLS files: " +
                            describeReturnCode(rc) +
                            ". Check that they exist and can be read by this process",
                        rc);
        }

        rc = mosquitto_tls_opts_set(mosq_, tls.verifyPeer ? kSslVerifyPeer : kSslVerifyNone,
                                    tls.tlsVersion.empty() ? 0 : tls.tlsVersion.c_str(),
                                    tls.ciphers.empty() ? 0 : tls.ciphers.c_str());
        if (rc != MOSQ_ERR_SUCCESS) {
            throw Error(ErrorKind::Config,
                        "libmosquitto would not take the TLS options: " +
                            describeReturnCode(rc),
                        rc);
        }

        if (!tls.verifyHostname) {
            rc = mosquitto_tls_insecure_set(mosq_, true);
            if (rc != MOSQ_ERR_SUCCESS) {
                throw Error(ErrorKind::Backend,
                            "libmosquitto would not turn hostname checking off: " +
                                describeReturnCode(rc),
                            rc);
            }
        }
    }

    // ---- the only thread that touches the connection ---------------------

    void loopThread() {
        for (;;) {
            bool shouldConnect = false;
            {
                std::unique_lock<std::mutex> lock(mutex_);
                if (stopRequested_) return;
                shouldConnect = connectRequested_;
                connectRequested_ = false;
            }

            if (shouldConnect) startConnecting();

            const int rc = mosquitto_loop(mosq_, kLoopTimeoutMs, 1);
            if (rc == MOSQ_ERR_SUCCESS) continue;

            // Either there is no connection yet, or one has just gone - and the
            // callbacks have already said which. mosquitto_loop() comes back at
            // once in that state, so pause rather than spin.
            std::unique_lock<std::mutex> lock(mutex_);
            if (stopRequested_) return;
            wake_.wait_for(lock, std::chrono::milliseconds(20));
        }
    }

    void startConnecting() {
        if (!mosq_) return;

        // Both of these block while the name is resolved and the socket comes
        // up, which is why they are called here and not from connect(): this
        // thread has nothing else to do, and apiMutex_ is deliberately not held,
        // so a publish() on another thread is not made to wait for DNS.
        //
        // mosquitto_reconnect() reuses the host and port of the first call, and
        // is the only one of the two that may be used on an instance that has
        // already connected once.
        const int rc =
            haveConnectedOnce_
                ? mosquitto_reconnect(mosq_)
                : mosquitto_connect(mosq_, config_.host.c_str(), config_.effectivePort(),
                                    static_cast<int>(config_.keepAlive.count()));

        if (rc == MOSQ_ERR_SUCCESS) {
            // The socket is up and CONNECT is on its way; the broker's answer
            // arrives in mosquitto_loop() as onConnect.
            haveConnectedOnce_ = true;
            std::lock_guard<std::mutex> lock(mutex_);
            attempting_ = true;
            return;
        }

        {
            std::lock_guard<std::mutex> lock(mutex_);
            attempting_ = false;
        }
        if (events_) events_->onConnectFailed(describeReturnCode(rc));
    }

    // ---- what libmosquitto calls, all of it on the loop thread -----------

    void handleConnect(int rc, int flags) {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            attempting_ = false;
            connected_ = (rc == 0);
        }
        if (!events_) return;

        if (rc == 0) {
            events_->onConnected((flags & 0x01) != 0);
        } else {
            events_->onConnectFailed(describeConnackCode(rc));
        }
    }

    void handleDisconnect(int rc) {
        bool wasConnected = false;
        bool wasAttempting = false;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            wasConnected = connected_;
            wasAttempting = attempting_;
            connected_ = false;
            attempting_ = false;
        }
        if (!events_) return;

        if (wasConnected) {
            events_->onDisconnected(rc == 0, rc == 0 ? "we asked for it"
                                                     : describeReturnCode(rc));
        } else if (wasAttempting) {
            // The socket was up, so mosquitto_connect() succeeded, but the
            // broker closed it before answering. That is a failed attempt, not
            // a lost connection, and the client is owed exactly one of the two.
            events_->onConnectFailed(describeReturnCode(rc));
        }
    }

    void handleMessage(const struct mosquitto_message* raw) {
        if (!events_ || !raw || !raw->topic) return;

        Message message;
        message.topic = raw->topic;
        if (raw->payload && raw->payloadlen > 0) {
            message.payload.assign(static_cast<const char*>(raw->payload),
                                   static_cast<std::size_t>(raw->payloadlen));
        }
        message.qos = (raw->qos >= 0 && raw->qos <= 2) ? qosFromInt(raw->qos)
                                                       : QoS::AtMostOnce;
        message.retained = raw->retain;
        events_->onMessage(message);
    }

    void handlePublish(int messageId) {
        if (events_) events_->onPublishComplete(messageId);
    }

    void handleLog(int level, const char* text) {
        if (!events_ || !text) return;
        events_->onBackendLog(levelOfMosquittoLog(level), std::string("libmosquitto: ") + text);
    }

    // ---- C callbacks, which carry our `this` in their obj -----------------

    static MosquittoBackend* self(void* obj) { return static_cast<MosquittoBackend*>(obj); }

#if LIBMOSQUITTO_VERSION_NUMBER >= 1005000
    static void onConnectWithFlagsThunk(struct mosquitto*, void* obj, int rc, int flags) {
        self(obj)->handleConnect(rc, flags);
    }
#else
    static void onConnectThunk(struct mosquitto*, void* obj, int rc) {
        self(obj)->handleConnect(rc, 0);
    }
#endif
    static void onDisconnectThunk(struct mosquitto*, void* obj, int rc) {
        self(obj)->handleDisconnect(rc);
    }
    static void onMessageThunk(struct mosquitto*, void* obj,
                               const struct mosquitto_message* message) {
        self(obj)->handleMessage(message);
    }
    static void onPublishThunk(struct mosquitto*, void* obj, int messageId) {
        self(obj)->handlePublish(messageId);
    }
    static void onLogThunk(struct mosquitto*, void* obj, int level, const char* text) {
        self(obj)->handleLog(level, text);
    }

    const Config config_;
    detail::LibraryGuard guard_;

    // Held for the length of every call into libmosquitto, and while the
    // instance is destroyed, so that a publish() racing with stop() cannot find
    // a pointer that has just been freed.
    std::mutex apiMutex_;
    struct mosquitto* mosq_;

    BackendEvents* events_;

    std::mutex mutex_;
    std::condition_variable wake_;
    bool stopRequested_;
    bool connectRequested_;
    bool haveConnectedOnce_;  // only the loop thread touches this
    bool connected_;
    bool attempting_;

    std::thread loop_;
};

}  // namespace

// The third of the three in mqttw/version.hpp, and the only one that depends on
// which MQTT library this was built with.
const char* backendVersion() {
    static const std::string text = []() -> std::string {
        int major = 0;
        int minor = 0;
        int revision = 0;
        mosquitto_lib_version(&major, &minor, &revision);
        std::ostringstream name;
        name << "libmosquitto/" << major << "." << minor << "." << revision;
        return name.str();
    }();
    return text.c_str();
}

std::unique_ptr<Backend> makeMosquittoBackend(const Config& config) {
    config.validate();
    return std::unique_ptr<Backend>(new MosquittoBackend(config));
}

std::unique_ptr<Client> makeClient(const Config& config) {
    return makeClient(config, makeMosquittoBackend(config));
}

}  // namespace mqttw
