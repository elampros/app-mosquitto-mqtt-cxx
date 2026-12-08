// mqttw - everything there is to say about reaching a broker.
//
// One struct, plain fields, usable defaults: a program that only has to reach a
// mosquitto on localhost sets `host` and nothing else. Every field says what it
// is for and what happens when it is left alone.
//
// https://github.com/elampros/app-mosquitto-mqtt-cxx

#ifndef MQTTW_CONFIG_HPP
#define MQTTW_CONFIG_HPP

#include "mqttw/compat.hpp"
#include "mqttw/types.hpp"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <string>

namespace mqttw {

// How the connection to the broker is protected.
//
// Nothing here is on by default: a program that wants TLS has to say so, and
// then it gets certificate verification whether it asks for it or not. Turning
// verification off is possible, because a development broker with a
// self-signed certificate is a real situation, but it has to be written down in
// the program or its configuration file, where a review can see it.
struct TlsOptions {
    bool enabled;  // false: plain TCP. true: TLS, and `port` usually becomes 8883

    // The certificate authority that signed the broker's certificate. One of
    // the two is required when `enabled`, unless `useSystemCaStore`.
    std::string caFile;  // a PEM file holding one or more certificates
    std::string caPath;  // a directory of PEM files, prepared with c_rehash

    // Trust the certificate store of the operating system. Needs
    // libmosquitto 2.0 or newer; older ones throw Error(ErrorKind::Unsupported).
    bool useSystemCaStore;

    // The client's own certificate, for a broker that asks for one (mutual
    // TLS). Both or neither.
    std::string certFile;
    std::string keyFile;
    std::string keyPassword;  // empty when the key is not encrypted

    // Check that the broker's certificate is signed by someone we trust. Off is
    // for a development broker and nothing else: with it off, anyone on the
    // path can be the broker.
    bool verifyPeer;

    // Check that the name in the broker's certificate is the host we asked for.
    // Off means a valid certificate for any host is accepted - which is most of
    // what verification was for.
    bool verifyHostname;

    std::string ciphers;     // empty: whatever OpenSSL thinks is right
    std::string tlsVersion;  // empty: the highest both sides have. e.g. "tlsv1.2"

    TlsOptions()
        : enabled(false),
          useSystemCaStore(false),
          verifyPeer(true),
          verifyHostname(true) {}
};

// An online/offline topic that is always right, even when the program is killed.
//
// The broker publishes `payload` by itself when the connection goes away
// without a goodbye - at once if the process died, or about 1.5 x keepAlive
// after the network went silent. That is MQTT's "last will", and it is the only
// way a program can be reported as gone by something other than itself.
//
// The client fills in the two cases the broker cannot:
//   on every connect it publishes `onlinePayload`
//   on stop() it publishes `payload` itself, because a clean disconnect
//   deliberately does not trigger the will
//
// With `retain` on, which is the default, whoever subscribes later is told the
// current state instead of waiting for the next change.
struct LastWill {
    std::string topic;                  // required, e.g. "myapp/status"
    std::string payload;                // "offline"
    Optional<std::string> onlinePayload;  // "online"; empty: publish nothing on connect
    QoS qos;                            // AtLeastOnce
    bool retain;                        // true

    LastWill() : payload("offline"), onlinePayload(std::string("online")),
                 qos(QoS::AtLeastOnce), retain(true) {}
};

// How to reach the broker, and how the client behaves once it has.
struct Config {
    // ---- the broker ------------------------------------------------------

    std::string host;     // required: a name or an address
    std::uint16_t port;   // 1883, or 8883 when TLS is on and this is left at 0

    // The name the broker knows this client by. Two live connections with the
    // same id throw each other off, in a loop, for as long as both run - so it
    // has to be unique per process. Left empty, the broker invents one, which
    // is fine only with cleanSession on: a session cannot be resumed under a
    // name nobody remembers.
    std::string clientId;

    std::string username;  // empty: connect anonymously
    std::string password;  // only with a username

    TlsOptions tls;

    // How often to ping when there is nothing to say. The broker gives up on a
    // silent client after about 1.5 times this.
    std::chrono::seconds keepAlive;

    // ---- defaults for every message --------------------------------------

    QoS qos;      // AtMostOnce; publish() and subscribe() may override it
    bool retain;  // false; publish() may override it

    // ---- the session -----------------------------------------------------

    // true: the broker forgets this client the moment it disconnects.
    // false: the broker keeps the subscriptions and the QoS 1 and 2 messages
    // that arrived while the client was away, and delivers them on reconnect.
    // A persistent session needs a clientId that does not change between runs.
    bool cleanSession;

    // ---- riding out a broker that is not there ---------------------------

    // The wait before a new attempt, doubling after each failure up to
    // reconnectMaxDelay. The first attempt is immediate.
    std::chrono::milliseconds reconnectMinDelay;
    std::chrono::milliseconds reconnectMaxDelay;

    // How long an attempt is given to come back with an answer, either way,
    // before it is written off and the backoff takes over.
    //
    // A reconnect loop whose whole purpose is to survive a broken network must
    // not be able to wedge, and a TCP connection to a host that answers
    // nothing at all - a firewall that drops instead of refusing - is exactly
    // the case that would wedge it.
    std::chrono::milliseconds connectTimeout;

    // Messages that have arrived and are waiting for their handler. Past this,
    // new arrivals are dropped and counted in Stats::receiveDropped, which is
    // the honest thing to do: the alternative is growing until the process is
    // killed, and a handler that cannot keep up will not catch up.
    std::size_t incomingQueueSize;

    // Messages published while there was no connection, kept to be sent when
    // there is one again. 0, the default, means publish() returns false
    // immediately instead - right for a status or a reading that is better
    // replaced by the next one than delivered late. Set it for messages that
    // matter one by one, and use QoS AtLeastOnce with them: the queue only
    // survives as long as the process does.
    std::size_t offlineQueueSize;

    // Refuse a payload larger than this with Error(ErrorKind::Payload), rather
    // than finding out from the broker. MQTT's own ceiling is 268435455 bytes,
    // and brokers are configured far below it - mosquitto's default is 1 MB.
    std::size_t maxPayloadBytes;

    Optional<LastWill> will;

    Config()
        : port(0),
          keepAlive(std::chrono::seconds(30)),
          qos(QoS::AtMostOnce),
          retain(false),
          cleanSession(true),
          reconnectMinDelay(std::chrono::milliseconds(1000)),
          reconnectMaxDelay(std::chrono::milliseconds(30000)),
          connectTimeout(std::chrono::milliseconds(15000)),
          incomingQueueSize(10000),
          offlineQueueSize(0),
          maxPayloadBytes(256 * 1024) {}

    // The port to actually connect to: `port` when it was set, otherwise 8883
    // with TLS and 1883 without.
    std::uint16_t effectivePort() const;

    // Throw Error(ErrorKind::Config) naming the first setting that cannot work.
    // makeClient() calls this, so a program only needs it to check a
    // configuration file before it starts anything.
    void validate() const;

    // A one-line description with no secret in it: "mqtts://broker:8883 as
    // sensor-1". For the log line a program writes when it starts.
    std::string describe() const;

    // Settings from the environment, for a container or a test run:
    //
    //   MQTTW_HOST  MQTTW_PORT  MQTTW_CLIENT_ID  MQTTW_USERNAME  MQTTW_PASSWORD
    //   MQTTW_TLS (1/true/yes to turn TLS on)  MQTTW_TLS_CAFILE
    //
    // Anything not in the environment keeps the default. Does not validate, so
    // that a program can fill the rest in afterwards.
    static Config fromEnvironment();
};

}  // namespace mqttw

#endif  // MQTTW_CONFIG_HPP
