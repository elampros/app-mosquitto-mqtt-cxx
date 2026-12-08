// The configuration file against a real Vault and a real broker.
//
// The unit tests cover the decision - which of the two sources the password
// comes from, and what happens to what comes back - through a CredentialSource
// of three lines. What they cannot cover is that app-vault-cxx is wired up
// correctly, which is what these are for, and it is a much smaller claim.
//
// They need a Vault. Anything will do, including a development one:
//
//   docker compose -f docker/compose.yml up -d
//   export MQTTW_TEST_VAULT_ADDR=http://127.0.0.1:8300
//   export MQTTW_TEST_VAULT_TOKEN=mqttw-test-root
//   ctest --test-dir build -L integration -V
//
// With MQTTW_TEST_VAULT_ADDR unset they report that they were skipped rather
// than failing: a machine with no Vault on it is the ordinary case, and a
// suite that is red there is a suite nobody runs.

#include "mqttw/error.hpp"
#include "mqttw/settings.hpp"

#include <catch2/catch.hpp>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <memory>
#include <sstream>
#include <string>

#include <unistd.h>

using mqttw::Config;
using mqttw::Credentials;
using mqttw::Error;
using mqttw::ErrorKind;
using mqttw::Settings;
using mqttw::VaultSettings;

namespace {

const std::chrono::milliseconds kPatience(10000);

std::string environmentValue(const char* name) {
    const char* value = std::getenv(name);
    return (value && *value) ? std::string(value) : std::string();
}

bool vaultIsAvailable() { return !environmentValue("MQTTW_TEST_VAULT_ADDR").empty(); }

// The settings a test starts from: Vault on, token auth, the secret this
// suite's fixture puts there.
VaultSettings vaultSettings() {
    VaultSettings settings;
    settings.enabled = true;
    settings.address = environmentValue("MQTTW_TEST_VAULT_ADDR");
    settings.token = environmentValue("MQTTW_TEST_VAULT_TOKEN");
    settings.secretPath = "mqtt/broker";
    return settings;
}

// A file in the system's temporary directory, removed when the test is done.
class TemporaryFile {
public:
    TemporaryFile(const std::string& name, const std::string& contents) {
        std::ostringstream path;
        const std::string directory = environmentValue("TMPDIR");
        path << (directory.empty() ? "/tmp" : directory) << "/mqttw-test-"
             << static_cast<long>(::getpid()) << "-" << name;
        path_ = path.str();

        std::ofstream file(path_.c_str());
        file << contents;
        file.close();
    }

    ~TemporaryFile() { std::remove(path_.c_str()); }

    const std::string& path() const { return path_; }

private:
    std::string path_;
};

std::string brokerHost() {
    const std::string host = environmentValue("MQTTW_HOST");
    return host.empty() ? "localhost" : host;
}

std::string brokerPort() {
    const std::string port = environmentValue("MQTTW_PORT");
    return port.empty() ? "1883" : port;
}

}  // namespace

TEST_CASE("the password comes out of Vault with a token", "[integration][vault]") {
    if (!vaultIsAvailable()) {
        WARN("skipped: MQTTW_TEST_VAULT_ADDR is not set");
        return;
    }

    const Credentials credentials = mqttw::fetchCredentialsFromVault(vaultSettings());
    CHECK(credentials.password == "s3cret-from-vault");
    CHECK(credentials.username == "sensor-from-vault");
}

TEST_CASE("a secret with only a password leaves the file's username alone",
          "[integration][vault]") {
    if (!vaultIsAvailable()) {
        WARN("skipped: MQTTW_TEST_VAULT_ADDR is not set");
        return;
    }

    VaultSettings settings = vaultSettings();
    settings.secretPath = "mqtt/password-only";

    const Credentials credentials = mqttw::fetchCredentialsFromVault(settings);
    CHECK(credentials.password == "only-a-password");
    CHECK(credentials.username.empty());  // the file's stands
}

TEST_CASE("a token in a file is read, which is how an agent delivers one",
          "[integration][vault]") {
    if (!vaultIsAvailable()) {
        WARN("skipped: MQTTW_TEST_VAULT_ADDR is not set");
        return;
    }

    // With a trailing newline, as every tool that writes one leaves it.
    const TemporaryFile tokenFile("token",
                                  environmentValue("MQTTW_TEST_VAULT_TOKEN") + "\n");

    VaultSettings settings = vaultSettings();
    settings.token.clear();
    settings.tokenFile = tokenFile.path();

    CHECK(mqttw::fetchCredentialsFromVault(settings).password == "s3cret-from-vault");
}

TEST_CASE("AppRole: a role_id in the file and a secret_id on disk",
          "[integration][vault]") {
    const std::string roleId = environmentValue("MQTTW_TEST_VAULT_ROLE_ID");
    const std::string secretIdFile = environmentValue("MQTTW_TEST_VAULT_SECRET_ID_FILE");
    if (!vaultIsAvailable() || roleId.empty() || secretIdFile.empty()) {
        WARN("skipped: MQTTW_TEST_VAULT_ROLE_ID or MQTTW_TEST_VAULT_SECRET_ID_FILE is "
             "not set");
        return;
    }

    VaultSettings settings = vaultSettings();
    settings.token.clear();
    settings.authMethod = "approle";
    settings.roleId = roleId;
    settings.secretIdFile = secretIdFile;

    // This is the path a service actually takes: no token anywhere, a role that
    // may read one secret and nothing else.
    CHECK(mqttw::fetchCredentialsFromVault(settings).password == "s3cret-from-vault");
}

TEST_CASE("what Vault refuses is reported as this library's own error",
          "[integration][vault]") {
    if (!vaultIsAvailable()) {
        WARN("skipped: MQTTW_TEST_VAULT_ADDR is not set");
        return;
    }

    SECTION("a path that is not there") {
        VaultSettings settings = vaultSettings();
        settings.secretPath = "mqtt/nothing-here";
        try {
            mqttw::fetchCredentialsFromVault(settings);
            FAIL("it should have thrown");
        } catch (const Error& error) {
            CHECK(error.kind() == ErrorKind::Credentials);
            CHECK(std::string(error.what()).find("mqtt/nothing-here") !=
                  std::string::npos);
        }
    }

    SECTION("a field the secret does not have") {
        VaultSettings settings = vaultSettings();
        settings.passwordKey = "not-a-field";
        try {
            mqttw::fetchCredentialsFromVault(settings);
            FAIL("it should have thrown");
        } catch (const Error& error) {
            CHECK(error.kind() == ErrorKind::Credentials);
            CHECK(std::string(error.what()).find("not-a-field") != std::string::npos);
        }
    }

    SECTION("a token Vault does not know") {
        VaultSettings settings = vaultSettings();
        settings.token = "not-a-real-token";
        try {
            mqttw::fetchCredentialsFromVault(settings);
            FAIL("it should have thrown");
        } catch (const Error& error) {
            CHECK(error.kind() == ErrorKind::Credentials);
        }
    }

    SECTION("a Vault that is not there") {
        VaultSettings settings = vaultSettings();
        settings.address = "http://127.0.0.1:1";
        try {
            mqttw::fetchCredentialsFromVault(settings);
            FAIL("it should have thrown");
        } catch (const Error& error) {
            CHECK(error.kind() == ErrorKind::Credentials);
        }
    }
}

// ---------------------------------------------------------------------------
//  the whole way: a file on disk to a connected client
// ---------------------------------------------------------------------------

TEST_CASE("a configuration file with vault off connects to the broker",
          "[integration][vault]") {
    std::ostringstream text;
    text << "{ \"mqtt\": { \"host\": \"" << brokerHost() << "\", \"port\": "
         << brokerPort() << ", \"client_id\": \"mqttw-vault-off\","
         << " \"username\": \"sensor\", \"password\": \"from-the-file\","
         << " \"vault\": { \"enabled\": false } } }";

    const TemporaryFile configFile("vault-off.json", text.str());

    // No Vault is needed for this one, and none is contacted: that is the point
    // of the flag.
    const Settings settings = mqttw::loadSettingsFromFile(configFile.path());
    CHECK_FALSE(settings.vault.enabled);

    const Config config = mqttw::resolveConfig(settings);
    CHECK(config.password == "from-the-file");

    std::unique_ptr<mqttw::Client> client = mqttw::makeClientFromFile(configFile.path());
    client->start();
    REQUIRE(client->waitUntilConnected(kPatience));
    client->stop();
}

TEST_CASE("a configuration file with vault on connects with the password from Vault",
          "[integration][vault]") {
    if (!vaultIsAvailable()) {
        WARN("skipped: MQTTW_TEST_VAULT_ADDR is not set");
        return;
    }

    // Exactly the file a service would ship, and the whole of what changes
    // between the two cases: "enabled": true, and no password in the file.
    std::ostringstream text;
    text << "{ \"mqtt\": {"
         << " \"host\": \"" << brokerHost() << "\","
         << " \"port\": " << brokerPort() << ","
         << " \"client_id\": \"mqttw-vault-on\","
         << " \"qos\": 1,"
         << " \"vault\": {"
         << "   \"enabled\": true,"
         << "   \"address\": \"" << environmentValue("MQTTW_TEST_VAULT_ADDR") << "\","
         << "   \"token\": \"" << environmentValue("MQTTW_TEST_VAULT_TOKEN") << "\","
         << "   \"secret_path\": \"mqtt/broker\""
         << " } } }";

    const TemporaryFile configFile("vault-on.json", text.str());

    const Settings settings = mqttw::loadSettingsFromFile(configFile.path());
    CHECK(settings.vault.enabled);
    CHECK(settings.password.empty());  // refused in the file when Vault is on

    const Config config = mqttw::resolveConfig(settings);
    CHECK(config.username == "sensor-from-vault");
    CHECK(config.password == "s3cret-from-vault");

    // The broker of docker/compose.yml is anonymous, so it does not check the
    // password. What this shows is that the whole path works: a file on disk,
    // a secret out of Vault, a connected client, and not one line of the
    // program between them that mentions either.
    std::unique_ptr<mqttw::Client> client = mqttw::makeClientFromFile(configFile.path());
    client->start();
    REQUIRE(client->waitUntilConnected(kPatience));
    CHECK(client->isConnected());
    client->stop();
}
