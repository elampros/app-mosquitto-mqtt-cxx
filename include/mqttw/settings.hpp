// mqttw - the settings as they appear in a JSON configuration file.
//
// Config (mqttw/config.hpp) is the shape a program wants: chrono durations,
// enums, an Optional will. This is the shape a file wants: plain numbers,
// strings and an "enabled" flag on anything that can be left out. The two are
// not the same thing, and keeping them apart is why neither has to compromise.
//
// A file looks like this, and every key has a default except the host:
//
//   {
//     "mqtt": {
//       "host": "broker.internal",
//       "client_id": "stock-counter",
//       "username": "sensor",
//       "password": "s3cret",
//       "qos": 1,
//       "vault": { "enabled": false }
//     }
//   }
//
// and the program reads it in one line:
//
//   std::unique_ptr<mqttw::Client> client = mqttw::makeClientFromFile(path);
//
// ---------------------------------------------------------------------------
//  the password, and the one flag that decides where it comes from
// ---------------------------------------------------------------------------
//
// "vault": { "enabled": false } - the default - means the password is the one
// in the file, and nothing talks to Vault. A development broker, a test, a
// machine with no Vault on it: it reads the file and carries on.
//
// "vault": { "enabled": true } means the password is fetched from Vault at
// startup and the one in the file is refused outright, so that a file cannot
// quietly hold a secret that is no longer used. Everything else in the file
// stays exactly the same.
//
// It is one line in a configuration file, and no part of the program changes
// between the two. Nothing here hands out a Vault type either: whether Vault
// was involved is not something the rest of the program should be able to ask.
//
// ---------------------------------------------------------------------------
//  as a section of the application's own settings
// ---------------------------------------------------------------------------
//
// A program that has a configuration file of its own does not need a second
// one. mqttw::Settings describes itself to an appconfig::Binder like any other
// section, so it drops into the settings class the program already has:
//
//   struct AppSettings {
//       std::string     site;
//       mqttw::Settings mqtt;
//
//       void describe(appconfig::Binder& binder) {
//           binder.required("site", site).notEmpty();
//           binder.section("mqtt", mqtt);
//       }
//   };
//
//   AppSettings settings = appconfig::loadFromFile<AppSettings>(path);
//   std::unique_ptr<mqttw::Client> client =
//       mqttw::makeClient(mqttw::resolveConfig(settings.mqtt));
//
// https://github.com/elampros/app-mosquitto-mqtt-cxx

#ifndef MQTTW_SETTINGS_HPP
#define MQTTW_SETTINGS_HPP

#include "mqttw/client.hpp"
#include "mqttw/config.hpp"

#include "appconfig/binder.hpp"

#include <functional>
#include <memory>
#include <string>

namespace mqttw {

// ---------------------------------------------------------------------------
//  "vault"
// ---------------------------------------------------------------------------

// Where the broker's password comes from, when it does not come from the file.
//
// Only `enabled` matters when it is false; the rest is not read and not
// checked, so a file that does not use Vault can leave the section out
// altogether or keep it at `{ "enabled": false }`.
struct VaultSettings {
    bool enabled;  // false: the password is the one in the file

    std::string address;         // "https://vault.internal:8200"; VAULT_ADDR when empty
    std::string vaultNamespace;  // Vault Enterprise; empty for OSS
    std::string kvMount;         // "secret"
    std::string secretPath;      // "mqtt/broker" - required when enabled
    std::string usernameKey;     // "username"; absent in the secret keeps the file's
    std::string passwordKey;     // "password"

    // "token" or "approle".
    //
    // token is for a development Vault and for a machine where something else -
    // a Vault agent, systemd - has already put a token on disk. approle is what
    // a service uses: a role_id that identifies it and a secret_id that proves
    // it, and a short-lived token in return.
    std::string authMethod;

    std::string token;        // with auth_method "token"; VAULT_TOKEN when empty
    std::string tokenFile;    // safer than the above: not visible in /proc
    std::string roleId;       // with auth_method "approle"
    std::string secretId;
    std::string secretIdFile;  // safer than the above
    std::string approleMount;  // "approle"

    std::string caFile;  // the authority that signed Vault's certificate
    bool verifyPeer;     // true; off is for a development Vault and nothing else

    VaultSettings()
        : enabled(false),
          kvMount("secret"),
          usernameKey("username"),
          passwordKey("password"),
          authMethod("token"),
          approleMount("approle"),
          verifyPeer(true) {}

    void describe(appconfig::Binder& binder);
};

// ---------------------------------------------------------------------------
//  "tls", "will", "reconnect", "queues"
// ---------------------------------------------------------------------------

struct TlsFileSettings {
    bool enabled;
    std::string caFile;
    std::string caPath;
    bool useSystemCaStore;  // needs libmosquitto 2.0
    std::string certFile;   // mutual TLS; both or neither
    std::string keyFile;
    bool verifyPeer;      // true; off means anyone on the path can be the broker
    bool verifyHostname;  // true
    std::string ciphers;
    std::string tlsVersion;  // "tlsv1.2"; empty is the highest both sides have

    TlsFileSettings()
        : enabled(false), useSystemCaStore(false), verifyPeer(true),
          verifyHostname(true) {}

    void describe(appconfig::Binder& binder);
};

struct WillFileSettings {
    bool enabled;  // false: no status topic at all
    std::string topic;
    std::string payload;        // "offline"
    std::string onlinePayload;  // "online"; empty publishes nothing on connect
    int qos;                    // 1
    bool retain;                // true

    WillFileSettings()
        : enabled(false), payload("offline"), onlinePayload("online"), qos(1),
          retain(true) {}

    void describe(appconfig::Binder& binder);
};

struct ReconnectFileSettings {
    int minDelayMs;        // 1000
    int maxDelayMs;        // 30000
    int connectTimeoutMs;  // 15000

    ReconnectFileSettings() : minDelayMs(1000), maxDelayMs(30000), connectTimeoutMs(15000) {}

    void describe(appconfig::Binder& binder);
};

struct QueueFileSettings {
    int incoming;  // 10000 - arrived, waiting for a handler
    int offline;   // 0 - published with no broker; 0 means drop instead

    QueueFileSettings() : incoming(10000), offline(0) {}

    void describe(appconfig::Binder& binder);
};

// ---------------------------------------------------------------------------
//  "mqtt"
// ---------------------------------------------------------------------------

struct Settings {
    std::string host;  // the only setting with no default
    int port;          // 0: 1883, or 8883 when TLS is on
    std::string clientId;
    std::string username;  // empty: connect anonymously
    std::string password;  // only without Vault; with it, this has to be empty
    int keepAliveSeconds;  // 30
    int qos;               // 0
    bool retain;           // false
    bool cleanSession;     // true
    int maxPayloadBytes;   // 262144

    ReconnectFileSettings reconnect;
    QueueFileSettings queues;
    WillFileSettings will;
    TlsFileSettings tls;
    VaultSettings vault;

    Settings()
        : port(0), keepAliveSeconds(30), qos(0), retain(false), cleanSession(true),
          maxPayloadBytes(262144) {}

    // What appconfig calls to read this section, write it back, or show what it
    // should look like. One description serves all three.
    void describe(appconfig::Binder& binder);

    // These settings as a Config, with the credentials left exactly as the file
    // had them - so with Vault enabled, without the password.
    //
    // resolveConfig() is what a program wants. This is for the program that
    // means to change something afterwards, and for tests.
    Config toConfig() const;
};

// A file whose root is { "mqtt": { ... } } and nothing else.
struct SettingsFile {
    Settings mqtt;

    void describe(appconfig::Binder& binder) { binder.section("mqtt", mqtt); }
};

// ---------------------------------------------------------------------------
//  reading a file
// ---------------------------------------------------------------------------

// Every one of these throws appconfig::ConfigError when the file cannot be read
// or does not say what it should. Its message names the file, the setting and
// the problem - "/etc/myapp.json: mqtt.port: 70000 is out of range 1..65535" -
// which is the whole reason appconfig reads the file rather than this library.
Settings loadSettingsFromFile(const std::string& path);

// `source` is what the messages call the text: a path, a URL, a column name. It
// is only ever shown, never opened.
Settings loadSettingsFromText(const std::string& text, const std::string& source);

// A file with every setting in it, at its default, to start from or to put in
// the documentation. `host` comes out empty, because it has no default.
std::string sampleSettingsText();
void saveSampleSettingsToFile(const std::string& path);

// ---------------------------------------------------------------------------
//  the password
// ---------------------------------------------------------------------------

// What Vault is asked for, or what the file already had.
struct Credentials {
    std::string username;  // empty keeps whatever the file said
    std::string password;
};

// Where resolveConfig() goes when `vault.enabled` is true.
//
// It is replaceable so that the decision - which of the two sources, and what
// to do with what comes back - is testable without a Vault, and so that a
// program which already holds a Vault token, or keeps its secrets somewhere
// else entirely, can use that instead.
typedef std::function<Credentials(const VaultSettings& settings)> CredentialSource;

// The default source: app-vault-cxx, reading one KV v2 secret.
//
// Throws Error(ErrorKind::Credentials) for anything that goes wrong - Vault
// sealed, the token refused, the path missing, the key not in the secret - with
// a message that says which. The exception is this library's own on purpose:
// nothing about app-vault-cxx reaches a program that uses mqttw, so a program
// has one exception type to catch whether its password came from a file or from
// Vault.
Credentials fetchCredentialsFromVault(const VaultSettings& settings);

// Settings into a Config that is ready for makeClient(), with the password in
// it wherever it came from.
//
// With `vault.enabled` false this is toConfig() plus validate(). With it true,
// `source` is asked for the credentials first - fetchCredentialsFromVault()
// when none is given.
//
// Throws Error(ErrorKind::Config) for settings that cannot work and
// Error(ErrorKind::Credentials) when the password could not be fetched.
Config resolveConfig(const Settings& settings,
                     const CredentialSource& source = CredentialSource());

// The whole thing: read the file, resolve the password, build the client.
// Nothing has touched the network when it returns - that starts at start().
std::unique_ptr<Client> makeClientFromFile(const std::string& path);

}  // namespace mqttw

#endif  // MQTTW_SETTINGS_HPP
