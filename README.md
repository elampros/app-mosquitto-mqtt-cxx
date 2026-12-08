# app-mosquitto-mqtt-cxx

MQTT for C++11 applications, built so that the application never sees the MQTT
library.

There is one header to include and one library to link. No `mosquitto.h`, no
`mosquitto_lib_init`, no loop to pump, no reconnect logic, and no mosquitto type
in any signature. Code written against this cannot grow a dependency on
libmosquitto by accident, because it is never shown one — and the day
libmosquitto has to be swapped for something else, the application does not
change.

```cpp
#include "mqttw/client.hpp"

mqttw::Config config;
config.host     = "broker.internal";
config.clientId = "stock-counter";

std::unique_ptr<mqttw::Client> client = mqttw::makeClient(config);

client->subscribe("stock/+/count", [](const mqttw::Message& message) {
    std::cout << message.topic << " -> " << message.payload << "\n";
});

client->start();                             // returns at once, broker or no broker
client->publish("stock/42/count", "17");
...
client->stop();
```

`start()` does not block and does not throw because the broker is down: it
starts trying, and keeps trying. Everything else works the same whether there
is a connection or not.

## Contents

1. [Requirements](#requirements)
2. [Build](#build)
3. [What it looks like](#what-it-looks-like)
4. [What it promises](#what-it-promises)
5. [What it refuses to do](#what-it-refuses-to-do)
6. [Design](#design)
7. [Configuration reference](#configuration-reference)
8. [Testing your own code against it](#testing-your-own-code-against-it)
9. [libmosquitto versions](#libmosquitto-versions)
10. [Tests](#tests)
11. [The rest of the family](#the-rest-of-the-family)
12. [Versioning](#versioning)
13. [Not done yet](#not-done-yet)

## Requirements

- A C++11 compiler. Plain C++11, extensions off: the stock gcc 4.8.5 of
  CentOS 7 is enough.
- CMake ≥ 3.5. On CentOS 7 use `cmake3`; the stock `cmake` is 2.8.12 and is too
  old.
- libmosquitto ≥ 1.4, with its development headers.

```bash
# CentOS 7 / RHEL
sudo yum install epel-release
sudo yum install mosquitto-devel cmake3

# Debian / Ubuntu
sudo apt install libmosquitto-dev cmake
```

Nothing else. No JSON library, no Boost, no fetched dependencies — Catch2 is
fetched, but only when the tests are built.

## Build

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
```

On CentOS 7, `cmake3` in place of `cmake`.

| Option | Default | |
|---|---|---|
| `MQTTW_BUILD_TESTS` | `ON` | the unit tests; fetches Catch2 v2 |
| `MQTTW_BUILD_EXAMPLES` | `ON` | `mqttw_publish` and `mqttw_subscribe` |
| `MQTTW_WERROR` | `OFF` | warnings become errors |
| `MQTTW_INTEGRATION_TESTS` | `OFF` | register the tests that need a broker |
| `MQTTW_MOSQUITTO_ROOT` | — | where to find libmosquitto, if it is somewhere unusual |

From another CMake project:

```cmake
add_subdirectory(external/app-mosquitto-mqtt-cxx)
target_link_libraries(my_app PRIVATE mqttw::mqttw)
```

libmosquitto is linked `PRIVATE`, so it does not reach your include path or
your link line. That is deliberate: if it did, the promise at the top of this
file would be a convention rather than a fact.

## What it looks like

### The settings are one struct with usable defaults

A program that only has to reach a broker on localhost sets `host` and nothing
else. Every field has a default that is right for the common case, and a comment
saying what happens when it is left alone.

```cpp
mqttw::Config config;
config.host         = "broker.internal";
config.clientId     = "stock-counter";   // unique per running process
config.qos          = mqttw::QoS::AtLeastOnce;
config.cleanSession = false;             // the broker keeps what we missed

// A status topic that is right even when the process is killed.
mqttw::LastWill will;
will.topic = "stock-counter/status";
config.will = will;

config.validate();   // throws Error, naming the setting, before anything starts
```

### Publishing and listening are separate interfaces

A service that publishes takes a `Publisher`, not a `Client`. It then cannot
start the connection, stop it, or subscribe behind its owner's back — and a test
can hand it two lines of recording double.

```cpp
class StockCounter {
public:
    explicit StockCounter(mqttw::Publisher& publisher) : publisher_(publisher) {}

    void counted(int shelf, int howMany) {
        publisher_.publish("stock/" + std::to_string(shelf) + "/count",
                           std::to_string(howMany),
                           mqttw::PublishOptions::retained());
    }

private:
    mqttw::Publisher& publisher_;
};
```

### A program that publishes and then exits

`publish()` does not wait for the broker, and neither does `stop()`. A one-shot
publisher says so:

```cpp
client->start();
client->publish("deploy/finished", version);
client->waitUntilDrained(std::chrono::seconds(10));   // acknowledged, not just sent
client->stop();
```

Without `waitUntilDrained`, a message published in the moment before the first
connection came up is counted as lost on the way out. With
`Config::offlineQueueSize` set, it is kept and goes out as soon as there is a
broker.

### The log goes where the program's log goes

A library has no business choosing a logging framework, or printing to a stream
nobody asked about, so by default the client's log lines go nowhere. Hand over
one function and they arrive in your format, your file, your timestamps.

```cpp
client->setLogSink([](mqttw::LogLevel level, const std::string& message) {
    myLogger.write(level, "mqtt: " + message);
});
```

Whatever the sink captures has to outlive the client — `stop()` writes log
lines, and the destructor calls `stop()`.

## What it promises

**A broker that is away is not an error.** It is the normal state of a network.
`start()` returns at once; subscriptions and publishes both work before the
first connection; the client reconnects with a backoff that doubles from
`reconnectMinDelay` to `reconnectMaxDelay`, for as long as the program runs. An
attempt that is answered neither way — a firewall that drops rather than
refuses — is given up on after `connectTimeout` and tried again, so the loop
cannot wedge.

**Subscriptions outlive connections.** Subscribe once, not once per connection.
Every filter is asked for again after every reconnect.

**`waitUntilConnected()` returns a connection that is fit to use.** It waits
until the subscriptions have been sent on that connection as well. They travel
over the same connection, so the broker handles them in order — which is what
lets a program subscribe to a topic, wait, publish to that topic, and still
receive its own message.

**Handlers never run on the socket's thread.** They run one at a time, in
arrival order, on a dispatcher thread of the client's own, so a slow handler
cannot stall the protocol or make the broker drop the connection. A handler that
throws is caught, logged, counted, and the handlers after it still run.

**`stop()` is a real goodbye.** It publishes the offline status itself (a clean
disconnect deliberately does not fire the broker's will), waits briefly for what
is already in flight, disconnects, and runs the handlers of the messages that
have already arrived before it returns. No handler runs after `stop()` has
returned, so a handler may capture something the caller destroys next. The
destructor calls it, so a program that exits by dropping the client still leaves
a correct status behind it.

**Queues have a bottom.** Both of them. Past `incomingQueueSize` a message that
has arrived is dropped and counted, rather than the process growing until it is
killed; past `offlineQueueSize`, so is one that was published with no broker to
send it to. `Stats` says how many, and the log says so the first time and then
once in a thousand.

**Nothing secret reaches the log.** `Config::describe()` names the broker, the
client id and the user, never the password. No payload is ever copied into a log
line or an error message.

**`mosquitto_lib_init()` is called once.** However many clients a process makes.
It is global, and getting it wrong shows up as a crash at shutdown, in a
different place every time.

## What it refuses to do

- **A topic with a wildcard in it, to publish to.** `publish()` throws rather
  than letting the broker close the connection and leave the reason in its own
  log. Filters are checked the same way, by MQTT's rules: `+` has to be a whole
  level, `#` has to be the last one.
- **A payload over `maxPayloadBytes`.** 256 KiB by default; mosquitto's own
  default ceiling is 1 MB.
- **Settings that cannot work.** A persistent session with no client id, a
  password with no username, a keep-alive below five seconds, TLS with nothing
  to verify the broker against, TLS files with TLS switched off. `validate()`
  names the first one it finds, so a bad configuration file fails at startup
  rather than at three in the morning.
- **`publish()` before `start()`, or after `stop()`.** That is a mistake in the
  program, not a state of the network, and dropping the message would hide it.
- **Being restarted.** A client that has been stopped cannot be started again;
  make a new one. There is no half-alive state to reason about.

## Design

### Two seams

```
         the application            include/mqttw/client.hpp
    ──────────────────────────────────────────────────────────────
         the client                 src/client_base.cpp
                                    reconnect, queues, dispatch, status, stats
    ──────────────────────────────────────────────────────────────
         Backend                    include/mqttw/backend.hpp
    ──────────────────────────────────────────────────────────────
         MosquittoBackend           src/mosquitto/
                                    the only files that include mosquitto.h
```

The first seam is the point of the library. The second is what makes it
trustworthy: everything above it is plain C++ with no MQTT library in it, and
all of it is tested against a `Backend` of a hundred lines rather than against a
broker. The integration tests then only have to show that libmosquitto is wired
up correctly, which is a much smaller claim.

`scripts/check-api-compat.sh` fails if a header under `include/` ever starts
including `mosquitto.h`. The promise is checked, not just stated.

### Three threads, one mutex

| thread | what it does |
|---|---|
| the caller's | `publish`, `subscribe`, `unsubscribe`, `stats` |
| the supervisor | every connection call into the backend: connect, the resubscribe after one succeeds, the online status, the flush of the offline queue |
| the dispatcher | the handlers, one message at a time |
| the backend's own | reads the socket; its events only set a flag or push onto a queue and wake somebody up |

The rule that keeps it deadlock-free: a call out of the client — into the
backend, into a handler, into the log sink — never happens with the mutex held.

### Why the backend runs its own loop

`mosquitto_loop_start()` does not just run the socket; it runs
`mosquitto_loop_forever()`, which reconnects on its own, with its own backoff. A
library whose `Config` documents a reconnect policy cannot have a second,
invisible one underneath, so the backend runs `mosquitto_loop()` in a thread of
its own and owns nothing but the socket. The policy stays where it is written
down and where it is tested.

The connect call that goes with `mosquitto_loop()` is the blocking one, so
`connect()` does not call it: it asks the backend's own thread to, and that
thread is the only one that ever touches the connection.

## Configuration reference

| | default | |
|---|---|---|
| `host` | — | required |
| `port` | `0` | 0 means 1883, or 8883 with TLS |
| `clientId` | empty | the broker invents one; required for a persistent session |
| `username` / `password` | empty | anonymous |
| `keepAlive` | 30 s | the broker gives up on a silent client after about 1.5× this |
| `qos` | `AtMostOnce` | the default for `publish()` and `subscribe()` |
| `retain` | `false` | the default for `publish()` |
| `cleanSession` | `true` | `false` keeps subscriptions and missed QoS 1/2 messages |
| `reconnectMinDelay` | 1 s | the first attempt is immediate |
| `reconnectMaxDelay` | 30 s | the backoff doubles up to here |
| `connectTimeout` | 15 s | an attempt answered neither way is written off |
| `incomingQueueSize` | 10000 | arrived, waiting for a handler |
| `offlineQueueSize` | `0` | published with no broker; 0 means drop instead |
| `maxPayloadBytes` | 256 KiB | refused with `ErrorKind::Payload` |
| `will` | none | the online/offline status topic |
| `tls` | off | see below |

`Config::fromEnvironment()` reads `MQTTW_HOST`, `MQTTW_PORT`,
`MQTTW_CLIENT_ID`, `MQTTW_USERNAME`, `MQTTW_PASSWORD`, `MQTTW_TLS` and
`MQTTW_TLS_CAFILE`, and leaves everything else at its default — for a container
or a test run.

### TLS

Nothing is on by default, and once `tls.enabled` is set, the certificate is
verified whether you ask for it or not. Turning verification off is possible,
because a development broker with a self-signed certificate is a real
situation, but it has to be written down where a review can see it.

```cpp
config.tls.enabled  = true;                           // port becomes 8883
config.tls.caFile   = "/etc/pki/tls/certs/our-ca.pem";
config.tls.certFile = "/etc/pki/tls/certs/client.pem";   // mutual TLS
config.tls.keyFile  = "/etc/pki/tls/private/client.key";
```

`tls.useSystemCaStore` needs libmosquitto 2.0 or newer and throws
`ErrorKind::Unsupported` on anything older. A libmosquitto built without TLS
throws `ErrorKind::Unsupported` too, with a message that says so, rather than
failing to connect for no stated reason.

## Testing your own code against it

`mqttw/backend.hpp` is public for this. A `Backend` of twenty lines that records
what was published, and hands back whatever the test wants to arrive, turns a
test that needed a broker, a port and a wait into one that runs in a
millisecond:

```cpp
std::unique_ptr<FakeBackend> fake(new FakeBackend);
FakeBackend* control = fake.get();
std::unique_ptr<mqttw::Client> client = mqttw::makeClient(config, std::move(fake));

client->start();
control->completeConnect();
control->deliver("stock/42/count", "17");

CHECK(control->published().size() == 1);
```

`tests/fake_backend.hpp` is one you can copy: it can refuse to connect, accept a
connection and then drop it, deliver a message, hold an acknowledgement back,
and say what was published and subscribed.

For code that only publishes, a double for `Publisher` is three lines and needs
none of this.

## libmosquitto versions

Built and tested against 2.0; compiled against 1.4 and 1.6 in CI. Every
difference is behind a check on `LIBMOSQUITTO_VERSION_NUMBER`, and
`scripts/check-api-compat.sh` is what proves those checks are right — a `#if`
that is never compiled is a comment.

| | needs | without it |
|---|---|---|
| the broker's "I still had your session" | 1.5 | reported as `false`; nothing acts on it |
| the broker's reason for refusing, in words | 1.5 | a table in this library says it instead |
| `tls.useSystemCaStore` | 2.0 | `ErrorKind::Unsupported`; use `caFile` |

```bash
scripts/check-api-compat.sh                     # 1.4, 1.6 and 2.0
scripts/check-api-compat.sh --version 1.4.15    # one of them
scripts/check-api-compat.sh --header /path/to/mosquitto.h
```

## Tests

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Debug -DMQTTW_WERROR=ON
cmake --build build -j
ctest --test-dir build --output-on-failure
```

The unit tests need no broker and no network.

With a broker, for the part that unit tests cannot reach — a real connection, a
real round trip, a binary payload, a retained message, a will, a queue that
drains, two clients in one process:

```bash
docker compose -f docker/compose.yml up -d
cmake -S . -B build -DMQTTW_INTEGRATION_TESTS=ON && cmake --build build -j
ctest --test-dir build -L integration --output-on-failure
docker compose -f docker/compose.yml down
```

Three threads and one mutex is exactly the shape of code that passes its tests
for months and then goes wrong on a busier machine, so the sanitizers are part
of the suite rather than an afterthought:

```bash
cmake -S . -B build-tsan -DCMAKE_BUILD_TYPE=Debug -DMQTTW_BUILD_EXAMPLES=OFF \
      -DCMAKE_CXX_FLAGS="-fsanitize=thread -g -O1"
cmake --build build-tsan -j
setarch -R ctest --test-dir build-tsan --output-on-failure
```

`setarch -R` turns address space randomisation off, which recent kernels
otherwise lay out in a way ThreadSanitizer will not accept.

### The examples

```bash
./build/examples/mqttw_subscribe localhost 'sensor/#' --status demo/status
./build/examples/mqttw_publish   localhost sensor/42/temp 21.5 --retain
./build/examples/mqttw_publish   localhost sensor/42/temp 21.5 --repeat --qos 2
```

Both take `--port`. Start the subscriber, restart the broker underneath it, and
watch it come back on its own.

## The rest of the family

This one has no dependency but libmosquitto, and it is meant to stay that way.
The pieces that would join it to the others belong behind CMake options that are
off by default, so that a program which wants only MQTT is not made to take a
JSON library with it:

- [**app-config-cxx**](https://github.com/elampros/app-config-cxx) — an `mqtt`
  section in a JSON configuration file, read and validated into a `Config`:
  `port` in 1…65535, `qos` one of three, `clientId` not empty.
- [**app-vault-cxx**](https://github.com/elampros/app-vault-cxx) — the broker's
  username, password and client certificate out of Vault, instead of in a
  configuration file in plain text.
- [**jsonw**](https://github.com/elampros/jsonw) — publishing and parsing a JSON
  payload in one step.

[**caelitus**](https://github.com/elampros/caelitus) is where this library comes
from: its `caelitus::mqtt` is the same design in C++17, and replacing it with
this one is what the first of those options is for.

## Versioning

Semantic, from 0.1.0. While the major version is 0, the interface may still
change between minor versions; the changes will be in the commit that makes
them.

The number lives in `include/mqttw/version.hpp` and CMake reads it out of there,
so the header a program compiles against and the version CMake reports cannot
drift apart. `mqttw::version()` is what the linked library says, which is not
always what the header said.

## Not done yet

- **MQTT 5.** No user properties, no subscription identifiers, no reason codes.
  The interface has nowhere to put them yet, which is the thing to fix first.
- **An encrypted private key.** `TlsOptions::keyPassword` throws
  `ErrorKind::Unsupported`: libmosquitto asks for the passphrase through a
  callback that carries no way back to this client. Store the key without one,
  with the file permissions to match.
- **A persistent offline queue.** The queue only lives as long as the process.
  Surviving a restart means a store, and the natural one here is
  [mysql-cpp-wrapper](https://github.com/elampros/mysql-cpp-wrapper) behind
  another option that is off by default.
- **An installed CMake package config.** `mqttwTargets.cmake` is installed, but
  not the `mqttwConfig.cmake` that would make `find_package(mqttw)` work; use
  `add_subdirectory` for now.
- **A websocket transport.** libmosquitto can, and nothing here exposes it.
