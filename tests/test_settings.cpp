// The configuration file, and the one flag that decides where the password
// comes from.
//
// No Vault runs here. The decision - which of the two sources, and what to do
// with what comes back - is tested through a CredentialSource of three lines,
// for the same reason the client is tested through a fake Backend: the branch
// is worth testing on every build, and a server is not available on every
// build.

#include "mqttw/error.hpp"
#include "mqttw/settings.hpp"

#include "appconfig/config_error.hpp"

#include <catch2/catch.hpp>

#include <string>

using mqttw::Config;
using mqttw::Credentials;
using mqttw::Error;
using mqttw::ErrorKind;
using mqttw::QoS;
using mqttw::Settings;
using mqttw::VaultSettings;

namespace {

Settings load(const std::string& text) {
    return mqttw::loadSettingsFromText(text, "the-test");
}

// What the file was refused for, or "" when it was accepted.
std::string complaint(const std::string& text) {
    try {
        load(text);
    } catch (const appconfig::ConfigError& error) {
        CHECK(error.source() == "the-test");
        return error.what();
    }
    return std::string();
}

const char* kSmallest = R"({ "mqtt": { "host": "broker.internal" } })";

}  // namespace

// ---------------------------------------------------------------------------
//  the file itself
// ---------------------------------------------------------------------------

TEST_CASE("a file with nothing but a host is enough, and the defaults are the Config ones") {
    const Settings settings = load(kSmallest);
    const Config config = settings.toConfig();

    CHECK(config.host == "broker.internal");
    CHECK(config.effectivePort() == 1883);
    CHECK(config.qos == QoS::AtMostOnce);
    CHECK(config.cleanSession);
    CHECK(config.keepAlive == std::chrono::seconds(30));
    CHECK(config.incomingQueueSize == 10000);
    CHECK(config.offlineQueueSize == 0);
    CHECK(config.maxPayloadBytes == 262144);
    CHECK_FALSE(config.will.hasValue());
    CHECK_FALSE(config.tls.enabled);
    CHECK_FALSE(settings.vault.enabled);

    // The defaults the file did not mention still have to make a usable Config.
    CHECK_NOTHROW(config.validate());
}

TEST_CASE("the host is the one setting with no default") {
    CHECK(complaint(R"({ "mqtt": { } })").find("host") != std::string::npos);
    CHECK(complaint(R"({ "mqtt": { "host": "" } })").find("empty") != std::string::npos);
}

TEST_CASE("a whole file reaches the Config it describes") {
    const Settings settings = load(R"({
      "mqtt": {
        "host": "broker.internal",
        "port": 8883,
        "client_id": "stock-counter",
        "username": "sensor",
        "password": "s3cret",
        "keep_alive_seconds": 45,
        "qos": 2,
        "retain": true,
        "clean_session": false,
        "max_payload_bytes": 4096,
        "reconnect": { "min_delay_ms": 250, "max_delay_ms": 8000, "connect_timeout_ms": 3000 },
        "queues": { "incoming": 64, "offline": 32 },
        "will": {
          "enabled": true,
          "topic": "stock-counter/status",
          "payload": "gone",
          "online_payload": "here",
          "qos": 1,
          "retain": true
        },
        "tls": {
          "enabled": true,
          "ca_file": "/etc/pki/tls/certs/our-ca.pem",
          "cert_file": "/etc/pki/tls/certs/client.pem",
          "key_file": "/etc/pki/tls/private/client.key",
          "verify_hostname": false,
          "tls_version": "tlsv1.2"
        }
      }
    })");

    const Config config = settings.toConfig();
    CHECK(config.port == 8883);
    CHECK(config.clientId == "stock-counter");
    CHECK(config.username == "sensor");
    CHECK(config.password == "s3cret");
    CHECK(config.keepAlive == std::chrono::seconds(45));
    CHECK(config.qos == QoS::ExactlyOnce);
    CHECK(config.retain);
    CHECK_FALSE(config.cleanSession);
    CHECK(config.maxPayloadBytes == 4096);
    CHECK(config.reconnectMinDelay == std::chrono::milliseconds(250));
    CHECK(config.reconnectMaxDelay == std::chrono::milliseconds(8000));
    CHECK(config.connectTimeout == std::chrono::milliseconds(3000));
    CHECK(config.incomingQueueSize == 64);
    CHECK(config.offlineQueueSize == 32);

    REQUIRE(config.will.hasValue());
    CHECK(config.will.value().topic == "stock-counter/status");
    CHECK(config.will.value().payload == "gone");
    CHECK(config.will.value().onlinePayload.value() == "here");
    CHECK(config.will.value().qos == QoS::AtLeastOnce);

    CHECK(config.tls.enabled);
    CHECK(config.tls.caFile == "/etc/pki/tls/certs/our-ca.pem");
    CHECK(config.tls.certFile == "/etc/pki/tls/certs/client.pem");
    CHECK(config.tls.verifyPeer);
    CHECK_FALSE(config.tls.verifyHostname);
    CHECK(config.tls.tlsVersion == "tlsv1.2");

    CHECK_NOTHROW(config.validate());
}

TEST_CASE("an empty online_payload means nothing is published on connect") {
    const Settings settings = load(R"({
      "mqtt": { "host": "h",
                "will": { "enabled": true, "topic": "s", "online_payload": "" } }
    })");
    REQUIRE(settings.toConfig().will.hasValue());
    CHECK_FALSE(settings.toConfig().will.value().onlinePayload.hasValue());
}

TEST_CASE("a key the file was not asked for is a typo, and is reported as one") {
    const std::string problem = complaint(R"({
      "mqtt": { "host": "h", "clientid": "oops" }
    })");
    CHECK(problem.find("clientid") != std::string::npos);
    CHECK(problem.find("unknown key") != std::string::npos);
}

TEST_CASE("a value out of range is named, with the range") {
    CHECK(complaint(R"({ "mqtt": { "host": "h", "port": 70000 } })")
              .find("mqtt.port") != std::string::npos);
    CHECK(complaint(R"({ "mqtt": { "host": "h", "qos": 3 } })")
              .find("mqtt.qos") != std::string::npos);
    CHECK(complaint(R"({ "mqtt": { "host": "h", "keep_alive_seconds": 1 } })")
              .find("keep_alive_seconds") != std::string::npos);
    CHECK(complaint(R"({ "mqtt": { "host": "h", "queues": { "incoming": 0 } } })")
              .find("incoming") != std::string::npos);
}

TEST_CASE("a value of the wrong type is named too") {
    CHECK(complaint(R"({ "mqtt": { "host": "h", "port": "1883" } })")
              .find("mqtt.port") != std::string::npos);
    CHECK(complaint(R"({ "mqtt": 7 })").find("mqtt") != std::string::npos);
}

TEST_CASE("the checks that span two settings") {
    CHECK(complaint(R"({ "mqtt": { "host": "h", "reconnect": { "min_delay_ms": 5000, "max_delay_ms": 1000 } } })")
              .find("max_delay_ms") != std::string::npos);

    CHECK(complaint(R"({ "mqtt": { "host": "h", "password": "p" } })")
              .find("username") != std::string::npos);

    CHECK(complaint(R"({ "mqtt": { "host": "h", "clean_session": false } })")
              .find("client_id") != std::string::npos);

    CHECK(complaint(R"({ "mqtt": { "host": "h", "will": { "enabled": true } } })")
              .find("topic") != std::string::npos);
}

TEST_CASE("certificate files with TLS switched off are refused, and the message says why") {
    const std::string problem = complaint(R"({
      "mqtt": { "host": "h", "tls": { "enabled": false, "ca_file": "/ca.pem" } }
    })");
    CHECK(problem.find("in the clear") != std::string::npos);

    CHECK(complaint(R"({ "mqtt": { "host": "h", "tls": { "enabled": true } } })")
              .find("nothing to verify") != std::string::npos);

    CHECK(complaint(R"({ "mqtt": { "host": "h", "tls": { "enabled": true, "ca_file": "/ca.pem", "cert_file": "/c.pem" } } })")
              .find("key_file") != std::string::npos);
}

TEST_CASE("the sample file reads back as the defaults it was written from") {
    const std::string sample = mqttw::sampleSettingsText();

    // Everything is in it, so that it can be copied and edited rather than
    // written from the documentation.
    CHECK(sample.find("\"host\"") != std::string::npos);
    CHECK(sample.find("\"vault\"") != std::string::npos);
    CHECK(sample.find("\"secret_path\"") != std::string::npos);
    CHECK(sample.find("\"tls\"") != std::string::npos);
    CHECK(sample.find("\"will\"") != std::string::npos);

    // host has no default, so the sample cannot be read back as it stands -
    // which is the honest thing for a sample of a file that needs a broker.
    CHECK(complaint(sample).find("host") != std::string::npos);

    std::string withHost = sample;
    const std::string empty = "\"host\":\"\"";
    const std::string::size_type where = withHost.find(empty);
    REQUIRE(where != std::string::npos);
    withHost.replace(where, empty.size(), "\"host\":\"h\"");

    const Config config = load(withHost).toConfig();
    CHECK(config.host == "h");
    CHECK_NOTHROW(config.validate());
}

// ---------------------------------------------------------------------------
//  "vault": { "enabled": false } - the password is in the file
// ---------------------------------------------------------------------------

TEST_CASE("with vault off, the password is the one in the file and nothing is asked") {
    const Settings settings = load(R"({
      "mqtt": { "host": "h", "username": "sensor", "password": "from-the-file",
                "vault": { "enabled": false } }
    })");

    bool asked = false;
    const Config config = mqttw::resolveConfig(settings, [&](const VaultSettings&) {
        asked = true;
        return Credentials();
    });

    CHECK(config.username == "sensor");
    CHECK(config.password == "from-the-file");
    CHECK_FALSE(asked);
}

TEST_CASE("with no vault section at all, the file still works") {
    const Config config = mqttw::resolveConfig(load(kSmallest));
    CHECK(config.host == "broker.internal");
    CHECK(config.password.empty());
}

TEST_CASE("with vault off, the rest of its section is not read and need not make sense") {
    // Nothing here would be accepted with enabled true: no secret_path, an
    // approle with no role_id. Switched off, it is not Vault's business and the
    // program starts.
    const Settings settings = load(R"({
      "mqtt": { "host": "h", "password": "", "username": "",
                "vault": { "enabled": false, "auth_method": "approle" } }
    })");
    CHECK_NOTHROW(mqttw::resolveConfig(settings));
}

// ---------------------------------------------------------------------------
//  "vault": { "enabled": true } - the password comes from Vault
// ---------------------------------------------------------------------------

TEST_CASE("with vault on, the password comes from the source and the file keeps the rest") {
    const Settings settings = load(R"({
      "mqtt": {
        "host": "broker.internal",
        "username": "sensor",
        "qos": 1,
        "vault": { "enabled": true, "address": "https://vault:8200",
                   "secret_path": "mqtt/broker" }
      }
    })");

    VaultSettings seen;
    const Config config = mqttw::resolveConfig(settings, [&](const VaultSettings& asked) {
        seen = asked;
        Credentials credentials;
        credentials.password = "from-vault";
        return credentials;
    });

    CHECK(seen.enabled);
    CHECK(seen.address == "https://vault:8200");
    CHECK(seen.secretPath == "mqtt/broker");
    CHECK(seen.kvMount == "secret");
    CHECK(seen.passwordKey == "password");
    CHECK(seen.authMethod == "token");

    CHECK(config.password == "from-vault");
    CHECK(config.username == "sensor");   // the file's, untouched
    CHECK(config.host == "broker.internal");
    CHECK(config.qos == QoS::AtLeastOnce);
}

TEST_CASE("a secret that carries a username overrides the file's") {
    const Settings settings = load(R"({
      "mqtt": { "host": "h", "username": "from-the-file",
                "vault": { "enabled": true, "address": "https://vault:8200",
                           "secret_path": "mqtt/broker" } }
    })");

    const Config config = mqttw::resolveConfig(settings, [](const VaultSettings&) {
        Credentials credentials;
        credentials.username = "from-vault";
        credentials.password = "p";
        return credentials;
    });
    CHECK(config.username == "from-vault");
}

TEST_CASE("a password in the file and vault on is refused: one of the two is left over") {
    const std::string problem = complaint(R"({
      "mqtt": { "host": "h", "username": "u", "password": "s3cret",
                "vault": { "enabled": true, "secret_path": "mqtt/broker" } }
    })");
    CHECK(problem.find("would never be used") != std::string::npos);
}

TEST_CASE("with vault on, its own section has to make sense") {
    CHECK(complaint(R"({ "mqtt": { "host": "h", "vault": { "enabled": true } } })")
              .find("secret_path") != std::string::npos);

    CHECK(complaint(R"({ "mqtt": { "host": "h", "vault": { "enabled": true, "secret_path": "p", "auth_method": "approle" } } })")
              .find("role_id") != std::string::npos);

    CHECK(complaint(R"({ "mqtt": { "host": "h", "vault": { "enabled": true, "secret_path": "p", "auth_method": "kerberos" } } })")
              .find("auth_method") != std::string::npos);

    CHECK(complaint(R"({ "mqtt": { "host": "h", "vault": { "enabled": true, "secret_path": "p", "token": "t", "token_file": "/f" } } })")
              .find("token_file") != std::string::npos);

    CHECK(complaint(R"({ "mqtt": { "host": "h", "vault": { "enabled": true, "secret_path": "p", "role_id": "r" } } })")
              .find("approle") != std::string::npos);
}

TEST_CASE("an approle section with a role_id and no secret_id is accepted") {
    // The secret_id is the one part that may be left for the environment to
    // supply, because that is where a Vault agent puts it.
    CHECK(complaint(R"({
      "mqtt": { "host": "h", "vault": { "enabled": true, "secret_path": "mqtt/broker",
                                        "auth_method": "approle", "role_id": "the-role" } }
    })").empty());
}

TEST_CASE("a Config that cannot work is still refused after the password arrives") {
    // Vault supplied a password, the file has no username, and MQTT cannot send
    // one without the other. Resolving has to fail rather than connect and be
    // refused by the broker for a reason nobody logged.
    const Settings settings = load(R"({
      "mqtt": { "host": "h",
                "vault": { "enabled": true, "address": "https://vault:8200",
                           "secret_path": "mqtt/broker" } }
    })");

    try {
        mqttw::resolveConfig(settings, [](const VaultSettings&) {
            Credentials credentials;
            credentials.password = "p";
            return credentials;
        });
        FAIL("it should have thrown");
    } catch (const Error& error) {
        CHECK(error.kind() == ErrorKind::Config);
        CHECK(std::string(error.what()).find("username") != std::string::npos);
    }
}

TEST_CASE("a source that cannot get the password says so as a mqttw error") {
    const Settings settings = load(R"({
      "mqtt": { "host": "h", "vault": { "enabled": true, "secret_path": "mqtt/broker" } }
    })");

    try {
        mqttw::resolveConfig(settings, [](const VaultSettings&) -> Credentials {
            throw Error(ErrorKind::Credentials, "Vault is sealed");
        });
        FAIL("it should have thrown");
    } catch (const Error& error) {
        CHECK(error.kind() == ErrorKind::Credentials);
    }
}

TEST_CASE("the real Vault source refuses what it cannot even attempt") {
    // No network is touched: these are refused before a client is built.
    VaultSettings settings;
    settings.enabled = true;

    try {
        mqttw::fetchCredentialsFromVault(settings);
        FAIL("it should have thrown");
    } catch (const Error& error) {
        CHECK(error.kind() == ErrorKind::Credentials);
        CHECK(std::string(error.what()).find("secret_path") != std::string::npos);
    }

    settings.secretPath = "mqtt/broker";
    settings.passwordKey.clear();
    try {
        mqttw::fetchCredentialsFromVault(settings);
        FAIL("it should have thrown");
    } catch (const Error& error) {
        CHECK(std::string(error.what()).find("password_key") != std::string::npos);
    }
}
