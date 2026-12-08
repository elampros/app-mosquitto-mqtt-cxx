# app-mosquitto-mqtt-cxx

MQTT for C++11 applications, built so that the application never sees the MQTT
library — and so that everything it needs to know comes out of one JSON file,
including the broker's password, whether that lives in the file or in Vault.

There is one header to include and one library to link. No `mosquitto.h`, no
`mosquitto_lib_init`, no loop to pump, no reconnect logic, and no mosquitto type
in any signature. Code written against this cannot grow a dependency on
libmosquitto by accident, because it is never shown one — and the day
libmosquitto has to be swapped for something else, the application does not
change.

```cpp
#include "mqttw/settings.hpp"

std::unique_ptr<mqttw::Client> client = mqttw::makeClientFromFile("/etc/myapp/mqtt.json");

client->subscribe("stock/+/count", [](const mqttw::Message& message) {
    std::cout << message.topic << " -> " << message.payload << "\n";
});

client->start();                             // returns at once, broker or no broker
client->publish("stock/42/count", "17");
...
client->stop();
```

```json
{
  "mqtt": {
    "host": "broker.internal",
    "client_id": "stock-counter",
    "username": "sensor",
    "qos": 1,
    "vault": {
      "enabled": true,
      "address": "https://vault.internal:8200",
      "secret_path": "mqtt/broker"
    }
  }
}
```

Set `"enabled": false` and put `"password": "..."` in the file instead: nothing
else in the file changes, and no line of the program changes either. That one
flag is the whole of the difference between a development machine with no Vault
on it and a production service that keeps no secret on disk.

`start()` does not block and does not throw because the broker is down: it
starts trying, and keeps trying. Everything else works the same whether there
is a connection or not.

## Contents

1. [Requirements](#requirements)
2. [Build](#build)
3. [The configuration file](#the-configuration-file)
4. [What it looks like](#what-it-looks-like)
5. [What it promises](#what-it-promises)
6. [What it refuses to do](#what-it-refuses-to-do)
7. [Design](#design)
8. [Configuration reference](#configuration-reference)
9. [Testing your own code against it](#testing-your-own-code-against-it)
10. [libmosquitto versions](#libmosquitto-versions)
11. [Tests](#tests)
12. [Versioning](#versioning)
13. [Not done yet](#not-done-yet)

## Requirements

- A C++11 compiler. Plain C++11, extensions off: the stock gcc 4.8.5 of
  CentOS 7 is enough.
- CMake ≥ 3.16, which is what app-vault-cxx asks for. On CentOS 7 use the
  `cmake3` package of EPEL, which is 3.17; the stock `cmake` is 2.8.12.
- libmosquitto ≥ 1.4, json-c, libcurl, OpenSSL, with their development headers.

```bash
# CentOS 7 / RHEL
sudo yum install epel-release
sudo yum install cmake3 mosquitto-devel json-c-devel libcurl-devel openssl-devel

# Debian / Ubuntu
sudo apt install cmake libmosquitto-dev libjson-c-dev libcurl4-openssl-dev libssl-dev
```

### The rest of the family, and why none of it is optional

Three of the libraries next to this one are part of it, not alternatives to it:

| | what it does here |
|---|---|
| [**jsonw**](https://github.com/elampros/jsonw) | json-c for C++11. JSON payloads, and what appconfig reads the file with |
| [**app-config-cxx**](https://github.com/elampros/app-config-cxx) | the settings describe themselves once, and that one description reads the file, writes it back, checks every value and prints a sample |
| [**app-vault-cxx**](https://github.com/elampros/app-vault-cxx) | the broker's password out of Vault, when the file says to |

They come in as submodules:

```bash
git clone --recurse-submodules https://github.com/elampros/app-mosquitto-mqtt-cxx
git submodule update --init          # in a clone that already exists
```

or from `-DMQTTW_JSONW_DIR=`, `-DMQTTW_APPCONFIG_DIR=`, `-DMQTTW_VAULT_DIR=`, or
from a checkout next to this one. A project that already adds any of them
defines the target, and this one uses it rather than building a second copy.

Making Vault an option that could be compiled out was the first design of this,
and it was wrong. It would mean two versions of the settings interface, with
the second one — the one without Vault — getting all the testing, and a
configuration file that means different things depending on how the binary was
built. The flag belongs in the file, where the person deploying it can read it,
and there is one build and one interface.

app-vault-cxx needs `nlohmann/json`; it fetches it if your distribution has no
package, which CentOS 7 does not. It can also use cpp-httplib instead of
libcurl, and fetches that too — so this project turns that off and uses libcurl,
which is on every machine it targets. Nothing is fetched at configure time
unless `nlohmann/json` is missing. Pass `-DVAULT_WITH_HTTPLIB=ON` to choose
otherwise.

## Build

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
```

On CentOS 7, `cmake3` in place of `cmake`.

| Option | Default | |
|---|---|---|
| `MQTTW_BUILD_TESTS` | `ON` | the unit tests; fetches Catch2 v2 |
| `MQTTW_BUILD_EXAMPLES` | `ON` | `mqttw_publish`, `mqttw_subscribe`, `mqttw_config` |
| `MQTTW_WERROR` | `OFF` | warnings become errors |
| `MQTTW_INTEGRATION_TESTS` | `OFF` | register the tests that need a broker |
| `MQTTW_MOSQUITTO_ROOT` | — | where to find libmosquitto, if it is somewhere unusual |

From another CMake project:

```cmake
add_subdirectory(external/app-mosquitto-mqtt-cxx)
target_link_libraries(my_app PRIVATE mqttw::mqttw)
```

libmosquitto and app-vault-cxx are linked `PRIVATE`, so neither reaches your
include path or your link line. That is deliberate in both cases: the MQTT
library is hidden because it is replaceable, and the Vault client is hidden
because whether Vault is used at all is a line in a configuration file and not
something your program should have to know about. jsonw and appconfig are
`PUBLIC`, because they are in the interface on purpose.

## The configuration file

### Where the password comes from

```json
"vault": { "enabled": false }
```

The default. The password is `"password"` in the same file, and nothing talks
to Vault — nothing is even built that would have to be reachable. A development
broker, a test, a machine with no Vault on it: it reads the file and carries on.
The rest of the `vault` section is not read and does not have to make sense, so
a file can keep a Vault stanza ready and switched off.

```json
"vault": {
  "enabled": true,
  "address": "https://vault.internal:8200",
  "secret_path": "mqtt/broker",
  "auth_method": "approle",
  "role_id": "e5a7...",
  "secret_id_file": "/run/secrets/mqtt-secret-id"
}
```

The password is fetched from Vault once, at startup, before anything connects.
A `"password"` in the file is then **refused outright** — a file that both names
Vault and keeps a password has one of the two left over and the reader cannot
tell which, so the program does not start until one of them goes.

`address` may be left out, and `VAULT_ADDR` is used, as the Vault CLI does;
likewise `VAULT_NAMESPACE` and `VAULT_CACERT`. With `auth_method` `"token"`,
`VAULT_TOKEN` and then `~/.vault-token` are used when the file names neither
`token` nor `token_file` — so a shell where `vault kv get` already works needs
nothing in the file but `"enabled": true` and a `secret_path`.

`role_id` is not secret: it names the application, and it belongs in the file.
`secret_id` is, so prefer `secret_id_file`, which is where a Vault agent, a
systemd unit or a Kubernetes secret leaves one. Left out altogether, it is taken
from `VAULT_SECRET_ID` or `VAULT_SECRET_ID_FILE`.

A secret that carries a `username` as well overrides the file's. One that does
not leaves the file's alone, which is the usual arrangement — a username is not
a secret and belongs with the host.

What goes wrong is reported as `mqttw::Error(ErrorKind::Credentials)`, with a
message that says which: Vault sealed, the token refused, the path missing, the
field not in the secret. The exception is this library's own on purpose, so a
program has one type to catch whether its password came from a file or from
Vault, and never has to name app-vault-cxx to build against mqttw.

### What a wrong file gets told

appconfig reads the file, so the message names the file, the setting and the
problem, and the program stops before it opens a socket:

```
/etc/myapp/mqtt.json: mqtt.port: 70000 is out of range 1..65535
/etc/myapp/mqtt.json: mqtt.clientid: unknown key
/etc/myapp/mqtt.json: mqtt.vault: secret_path is needed when enabled is true: ...
/etc/myapp/mqtt.json: mqtt: password is set and vault.enabled is true, so the
                      password in this file would never be used; take it out, or
                      set vault.enabled to false
```

A key that was not asked for is a typo, and is reported as one. That is worth
more than it sounds: `"clientid"` instead of `"client_id"` otherwise means a
broker-assigned client id, a session that is never resumed, and an afternoon.

These come out as `appconfig::ConfigError`, which carries the file, the setting
and the problem separately as well as in `what()`. It is not translated into
`mqttw::Error`, because translating it would throw away the best part of it.

### A file to start from

```bash
./build/examples/mqttw_config --sample > /etc/myapp/mqtt.json
```

Every setting, at its default, written from the same `describe()` that reads a
file — so it cannot drift out of step with what the program accepts. `host` is
the only setting with no default, and comes out empty.

### As a section of the application's own settings

A program with a configuration file of its own does not need a second one.
`mqttw::Settings` describes itself like any other section:

```cpp
struct AppSettings {
    std::string     site;
    mqttw::Settings mqtt;

    void describe(appconfig::Binder& binder) {
        binder.required("site", site).notEmpty();
        binder.section("mqtt", mqtt);
    }
};

AppSettings settings = appconfig::loadFromFile<AppSettings>(path);
auto client = mqttw::makeClient(mqttw::resolveConfig(settings.mqtt));
```

### Somewhere else entirely

`resolveConfig` takes the source of the password as an argument, so a program
that already holds a Vault token, or keeps its secrets in something else
altogether, uses that instead — and so the branch is testable without a Vault:

```cpp
mqttw::Config config = mqttw::resolveConfig(settings, [](const mqttw::VaultSettings&) {
    mqttw::Credentials credentials;
    credentials.password = myOwnSecretStore.get("mqtt");
    return credentials;
});
```

## What it looks like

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

### JSON payloads

```cpp
#include "mqttw/json.hpp"

jsonw::JsonValue reading = jsonw::JsonValue::createEmptyObject();
reading.setInt("count", 17);
mqttw::publishJson(*client, "stock/42", reading);

client->subscribe("stock/+", mqttw::jsonHandler(
    [](const mqttw::Message& message, const jsonw::JsonValue& json) {
        store(message.topic, json.getInt("count"));
    },
    [](const mqttw::Message& message) {           // optional
        std::clog << "not JSON on " << message.topic << "\n";
    }));
```

A payload that is not JSON never reaches the handler. With no second function
it is counted in `Stats::handlerErrors` and written to the log sink: never
silent, never fatal.

### A program that publishes and then exits

`publish()` does not wait for the broker, and neither does `stop()`:

```cpp
client->start();
client->publish("deploy/finished", version);
client->waitUntilDrained(std::chrono::seconds(10));   // acknowledged, not just sent
client->stop();
```

That needs `"queues": { "offline": 1000 }` in the file, or there is nowhere to
keep a message published before the first connection and `waitUntilDrained`
will have nothing to wait for. With the default of `0`, wait for the connection
first instead:

```cpp
client->start();
client->waitUntilConnected(std::chrono::seconds(10));
client->publish("deploy/finished", version);
```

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
`min_delay_ms` to `max_delay_ms`, for as long as the program runs. An attempt
that is answered neither way — a firewall that drops rather than refuses — is
given up on after `connect_timeout_ms` and tried again, so the loop cannot
wedge.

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

**Queues have a bottom.** Both of them. Past `queues.incoming` a message that
has arrived is dropped and counted, rather than the process growing until it is
killed; past `queues.offline`, so is one that was published with no broker to
send it to. `Stats` says how many, and the log says so the first time and then
once in a thousand.

**Nothing secret reaches the log.** `Config::describe()` names the broker, the
client id and the user, never the password. No payload is ever copied into a log
line or an error message, and nothing that comes out of Vault is either.

**`mosquitto_lib_init()` is called once.** However many clients a process makes.
It is global, and getting it wrong shows up as a crash at shutdown, in a
different place every time.

## What it refuses to do

- **A topic with a wildcard in it, to publish to.** `publish()` throws rather
  than letting the broker close the connection and leave the reason in its own
  log. Filters are checked the same way, by MQTT's rules: `+` has to be a whole
  level, `#` has to be the last one.
- **A payload over `max_payload_bytes`.** 256 KiB by default; mosquitto's own
  default ceiling is 1 MB.
- **Settings that cannot work.** A persistent session with no client id, a
  password with no username, a keep-alive below five seconds, TLS with nothing
  to verify the broker against, certificate files with TLS switched off, a
  password in a file that says the password comes from Vault, an AppRole with no
  `role_id`. Every one of them is reported with the key that has to change.
- **`publish()` before `start()`, or after `stop()`.** That is a mistake in the
  program, not a state of the network, and dropping the message would hide it.
- **Being restarted.** A client that has been stopped cannot be started again;
  make a new one. There is no half-alive state to reason about.

## Design

### Two seams

```
         the application            mqttw/client.hpp, settings.hpp, json.hpp
    ──────────────────────────────────────────────────────────────
         the client                 src/client_base.cpp
                                    reconnect, queues, dispatch, status, stats
    ──────────────────────────────────────────────────────────────
         Backend                    mqttw/backend.hpp
    ──────────────────────────────────────────────────────────────
         MosquittoBackend           src/mosquitto/
                                    the only files that include mosquitto.h
```

The first seam is the point of the library. The second is what makes it
trustworthy: everything above it is plain C++ with no MQTT library in it, and
all of it is tested against a `Backend` of a hundred lines rather than against a
broker. The integration tests then only have to show that libmosquitto is wired
up correctly, which is a much smaller claim.

`src/vault_credentials.cpp` is the same arrangement for Vault: the one file that
includes a vault header, reached through a `CredentialSource` that a test can
replace in three lines. Which of the two sources a password comes from is
decided and tested without a Vault anywhere; what the integration tests add is
that app-vault-cxx is wired up correctly.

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
library whose configuration file documents a reconnect policy cannot have a
second, invisible one underneath, so the backend runs `mosquitto_loop()` in a
thread of its own and owns nothing but the socket. The policy stays where it is
written down and where it is tested.

The connect call that goes with `mosquitto_loop()` is the blocking one, so
`connect()` does not call it: it asks the backend's own thread to, and that
thread is the only one that ever touches the connection.

### The password and `std::string`

It arrives from Vault in a `vault::SecureString`, which wipes itself, and
leaves in a plain `std::string`. That is not an oversight: libmosquitto wants a
`const char*` it can keep, so the password ends up in a plain buffer whatever
this library does, and pretending otherwise would be theatre. What it does do is
hold it for as short a time as it can and never put it in a log line or an
exception message.

## Configuration reference

The file is one `"mqtt"` object. Every key has a default except `host`.

| key | default | |
|---|---|---|
| `host` | — | required |
| `port` | `0` | 0 means 1883, or 8883 when TLS is on |
| `client_id` | `""` | the broker invents one; required for a persistent session |
| `username` | `""` | anonymous |
| `password` | `""` | only with `vault.enabled` false |
| `keep_alive_seconds` | `30` | the broker gives up on a silent client after about 1.5× this |
| `qos` | `0` | the default for publishing and subscribing |
| `retain` | `false` | the default for publishing |
| `clean_session` | `true` | `false` keeps subscriptions and missed QoS 1/2 messages |
| `max_payload_bytes` | `262144` | refused with `ErrorKind::Payload` |
| `reconnect.min_delay_ms` | `1000` | the first attempt is immediate |
| `reconnect.max_delay_ms` | `30000` | the backoff doubles up to here |
| `reconnect.connect_timeout_ms` | `15000` | an attempt answered neither way is written off |
| `queues.incoming` | `10000` | arrived, waiting for a handler |
| `queues.offline` | `0` | published with no broker; 0 means drop instead |
| `will.enabled` | `false` | the online/offline status topic |
| `will.topic` | `""` | required when enabled |
| `will.payload` / `will.online_payload` | `"offline"` / `"online"` | an empty `online_payload` publishes nothing on connect |
| `will.qos` / `will.retain` | `1` / `true` | |
| `tls.enabled` | `false` | |
| `tls.ca_file` / `tls.ca_path` | `""` | one of these, or `use_system_ca_store` |
| `tls.use_system_ca_store` | `false` | needs libmosquitto 2.0 |
| `tls.cert_file` / `tls.key_file` | `""` | mutual TLS; both or neither |
| `tls.verify_peer` / `tls.verify_hostname` | `true` / `true` | off is for a development broker and nothing else |
| `tls.ciphers` / `tls.tls_version` | `""` | `"tlsv1.2"`; empty is the highest both sides have |
| `vault.enabled` | `false` | |
| `vault.address` | `""` | `VAULT_ADDR` when empty |
| `vault.namespace` | `""` | Vault Enterprise |
| `vault.kv_mount` | `"secret"` | |
| `vault.secret_path` | `""` | required when enabled |
| `vault.username_key` / `vault.password_key` | `"username"` / `"password"` | the fields of the secret |
| `vault.auth_method` | `"token"` | or `"approle"` |
| `vault.token` / `vault.token_file` | `""` | `VAULT_TOKEN`, then `~/.vault-token` |
| `vault.role_id` | `""` | required with `"approle"`; not secret |
| `vault.secret_id` / `vault.secret_id_file` | `""` | prefer the file |
| `vault.approle_mount` | `"approle"` | |
| `vault.ca_file` | `""` | the authority that signed Vault's certificate |
| `vault.verify_peer` | `true` | the file wins over `VAULT_SKIP_VERIFY`, in both directions |

Nothing in the TLS section is on by default, and once `tls.enabled` is set the
certificate is verified whether you ask for it or not. Turning verification off
is possible, because a development broker with a self-signed certificate is a
real situation, but it has to be written down where a review can see it.

`Config::fromEnvironment()` is still there for a container or a test run, and
reads `MQTTW_HOST`, `MQTTW_PORT`, `MQTTW_CLIENT_ID`, `MQTTW_USERNAME`,
`MQTTW_PASSWORD`, `MQTTW_TLS` and `MQTTW_TLS_CAFILE`.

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
none of this. For code that reads a configuration file, pass a
`CredentialSource` and no Vault is needed either.

## libmosquitto versions

Built and tested against 2.0; compiled against 1.4 and 1.6 in CI. Every
difference is behind a check on `LIBMOSQUITTO_VERSION_NUMBER`, and
`scripts/check-api-compat.sh` is what proves those checks are right — a `#if`
that is never compiled is a comment.

| | needs | without it |
|---|---|---|
| the broker's "I still had your session" | 1.5 | reported as `false`; nothing acts on it |
| the broker's reason for refusing, in words | 1.5 | a table in this library says it instead |
| `tls.use_system_ca_store` | 2.0 | `ErrorKind::Unsupported`; use `ca_file` |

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

The unit tests need no broker, no Vault and no network. That includes the
settings and the choice between the two password sources, which is why those are
run on every build and not only where a Vault happens to be.

With a broker and a Vault, for the part unit tests cannot reach — a real
connection, a real round trip, a binary payload, a retained message, a will, a
queue that drains, two clients in one process, and a password out of Vault by
token, by token file and by AppRole:

```bash
docker compose -f docker/compose.yml up -d
eval "$(docker/seed-vault.sh --export)"
cmake -S . -B build -DMQTTW_INTEGRATION_TESTS=ON && cmake --build build -j
ctest --test-dir build -L integration --output-on-failure
docker compose -f docker/compose.yml down
```

The broker is on 18830 and the Vault on 8300, both bound to localhost. The usual
ports are very often already taken on a developer's machine, by the broker or
the Vault of another project, and a test suite that quietly talks to those is
worse than one that does not run. Without `MQTTW_TEST_VAULT_ADDR` the Vault
tests report that they were skipped rather than failing.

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
./build/examples/mqttw_config --sample > mqtt.json
./build/examples/mqttw_config mqtt.json 'sensor/#'

./build/examples/mqttw_subscribe localhost 'sensor/#' --port 18830 --status demo/status
./build/examples/mqttw_publish   localhost sensor/42/temp 21.5 --port 18830 --retain
./build/examples/mqttw_publish   localhost sensor/42/temp 21.5 --repeat --qos 2
```

Start the subscriber, restart the broker underneath it, and watch it come back
on its own.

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
- **A token that is renewed.** The password is fetched once, at startup. A
  broker that rotates its password, or a Vault lease that has to be renewed for
  the client to keep working, needs the credentials to be fetched again and the
  connection remade; app-vault-cxx can renew, and nothing here asks it to.
- **An encrypted private key.** `tls.key_file` cannot be a key with a
  passphrase: libmosquitto asks for one through a callback that carries no way
  back to this client. `ErrorKind::Unsupported` says so. Store the key without
  one, with the file permissions to match.
- **A persistent offline queue.** The queue only lives as long as the process.
  Surviving a restart means a store, and the natural one here is
  [mysql-cpp-wrapper](https://github.com/elampros/mysql-cpp-wrapper).
- **`find_package(mqttw)`.** The library and its headers install; a CMake
  package config does not, because it would have to name jsonw, appconfig and
  vault as dependencies and those are not installed either. `add_subdirectory`
  is the supported way.
- **A websocket transport.** libmosquitto can, and nothing here exposes it.

[**caelitus**](https://github.com/elampros/caelitus) is where this library comes
from: its `caelitus::mqtt` is the same design in C++17, and replacing it with
this one — now that the settings and the JSON go through the same libraries
caelitus already uses — is the next thing to do.
