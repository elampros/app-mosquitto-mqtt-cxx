#include "mqttw/settings.hpp"

#include "mqttw/error.hpp"

#include "appconfig/appconfig.hpp"

#include <string>

namespace mqttw {
namespace {

// MQTT's own ceiling, and the one Config::validate() enforces too.
const int kMaxPayloadCeiling = 268435455;

}  // namespace

// ---------------------------------------------------------------------------
//  "vault"
// ---------------------------------------------------------------------------

void VaultSettings::describe(appconfig::Binder& binder) {
    binder.optional("enabled", enabled, false);

    // Every key is bound whether Vault is in use or not, because appconfig
    // reports a key it was not told about as a typo - which is what you want
    // from it - and a section that is switched off still has its keys in the
    // file.
    binder.optional("address", address, std::string());
    binder.optional("namespace", vaultNamespace, std::string());
    binder.optional("kv_mount", kvMount, std::string("secret"));
    binder.optional("secret_path", secretPath, std::string());
    binder.optional("username_key", usernameKey, std::string("username"));
    binder.optional("password_key", passwordKey, std::string("password"));
    binder.optional("auth_method", authMethod, std::string("token"))
        .oneOf({std::string("token"), std::string("approle")});
    binder.optional("token", token, std::string());
    binder.optional("token_file", tokenFile, std::string());
    binder.optional("role_id", roleId, std::string());
    binder.optional("secret_id", secretId, std::string());
    binder.optional("secret_id_file", secretIdFile, std::string());
    binder.optional("approle_mount", approleMount, std::string("approle"));
    binder.optional("ca_file", caFile, std::string());
    binder.optional("verify_peer", verifyPeer, true);

    // With Vault switched off, none of the above is read and none of it has to
    // make sense. That is the point of the flag: a machine with no Vault on it
    // reads the file and carries on.
    if (!enabled) return;

    binder.require(!secretPath.empty(),
                   "secret_path is needed when enabled is true: it is the KV v2 path "
                   "holding the broker's password, for example \"mqtt/broker\"");
    binder.require(!passwordKey.empty(),
                   "password_key must not be empty: it is the field of the secret the "
                   "password is in");
    binder.require(!kvMount.empty(),
                   "kv_mount must not be empty; Vault's own default is \"secret\"");

    binder.require(token.empty() || tokenFile.empty(),
                   "token and token_file are both set; give one of them. token_file is "
                   "the safer of the two - an environment or a config file is readable "
                   "by anything that can read /proc or the disk");
    binder.require(secretId.empty() || secretIdFile.empty(),
                   "secret_id and secret_id_file are both set; give one of them, and "
                   "prefer secret_id_file");

    if (authMethod == "approle") {
        // role_id is not secret - it names the application - so it belongs in
        // the file. The secret_id may be left out, and is then taken from
        // VAULT_SECRET_ID or VAULT_SECRET_ID_FILE, which is how a Vault agent
        // or a systemd unit usually supplies it.
        binder.require(!roleId.empty(),
                       "role_id is needed when auth_method is \"approle\"");
    } else {
        binder.require(roleId.empty() && secretId.empty() && secretIdFile.empty(),
                       "role_id, secret_id and secret_id_file belong to auth_method "
                       "\"approle\"; this section says \"token\"");
    }

    // address and token may both be empty: Vault's own environment -
    // VAULT_ADDR, VAULT_TOKEN, and ~/.vault-token as the CLI does - is then
    // used, which is what makes a development shell work with no file at all.
}

// ---------------------------------------------------------------------------
//  "tls"
// ---------------------------------------------------------------------------

void TlsFileSettings::describe(appconfig::Binder& binder) {
    binder.optional("enabled", enabled, false);
    binder.optional("ca_file", caFile, std::string());
    binder.optional("ca_path", caPath, std::string());
    binder.optional("use_system_ca_store", useSystemCaStore, false);
    binder.optional("cert_file", certFile, std::string());
    binder.optional("key_file", keyFile, std::string());
    binder.optional("verify_peer", verifyPeer, true);
    binder.optional("verify_hostname", verifyHostname, true);
    binder.optional("ciphers", ciphers, std::string());
    binder.optional("tls_version", tlsVersion, std::string());

    // Files given with TLS switched off would be a connection in the clear that
    // looks encrypted in the file, which is the kind of mistake that survives a
    // review. Reported here rather than left to Config::validate(), because
    // here the message can name the key the reader has to change.
    binder.require(enabled || (caFile.empty() && caPath.empty() && certFile.empty() &&
                               keyFile.empty()),
                   "enabled is false but certificate files are given, so the connection "
                   "would be in the clear; set enabled to true, or take the files out");

    if (!enabled) return;

    binder.require(!caFile.empty() || !caPath.empty() || useSystemCaStore,
                   "there is nothing to verify the broker against: set ca_file, ca_path, "
                   "or use_system_ca_store");
    binder.require(certFile.empty() == keyFile.empty(),
                   "a client certificate needs both cert_file and key_file; only one of "
                   "them was given");
}

// ---------------------------------------------------------------------------
//  "will"
// ---------------------------------------------------------------------------

void WillFileSettings::describe(appconfig::Binder& binder) {
    binder.optional("enabled", enabled, false);
    binder.optional("topic", topic, std::string());
    binder.optional("payload", payload, std::string("offline"));
    binder.optional("online_payload", onlinePayload, std::string("online"));
    binder.optional("qos", qos, 1).inRange(0, 2);
    binder.optional("retain", retain, true);

    if (!enabled) return;

    binder.require(!topic.empty(),
                   "topic is needed when enabled is true: it is where the online and "
                   "offline status is published");
}

// ---------------------------------------------------------------------------
//  "reconnect" and "queues"
// ---------------------------------------------------------------------------

void ReconnectFileSettings::describe(appconfig::Binder& binder) {
    // A minimum of 1 ms rather than 0: a broker that is down would otherwise be
    // retried in a tight loop.
    binder.optional("min_delay_ms", minDelayMs, 1000).inRange(1, 3600000);
    binder.optional("max_delay_ms", maxDelayMs, 30000).inRange(1, 3600000);
    binder.optional("connect_timeout_ms", connectTimeoutMs, 15000).inRange(1, 600000);

    binder.require(maxDelayMs >= minDelayMs,
                   "max_delay_ms is below min_delay_ms");
}

void QueueFileSettings::describe(appconfig::Binder& binder) {
    binder.optional("incoming", incoming, 10000).atLeast(1);
    // 0 is meaningful here: no offline queue, so a message published with no
    // broker is dropped at once rather than kept.
    binder.optional("offline", offline, 0).atLeast(0);
}

// ---------------------------------------------------------------------------
//  "mqtt"
// ---------------------------------------------------------------------------

void Settings::describe(appconfig::Binder& binder) {
    binder.required("host", host).notEmpty();
    // 0 is not a port; it means "whatever goes with the tls setting", 1883 or
    // 8883. Writing it out is how a file says it does not care.
    binder.optional("port", port, 0).inRange(0, 65535);
    binder.optional("client_id", clientId, std::string());
    binder.optional("username", username, std::string());
    binder.optional("password", password, std::string());
    binder.optional("keep_alive_seconds", keepAliveSeconds, 30).inRange(5, 65535);
    binder.optional("qos", qos, 0).inRange(0, 2);
    binder.optional("retain", retain, false);
    binder.optional("clean_session", cleanSession, true);
    binder.optional("max_payload_bytes", maxPayloadBytes, 262144)
        .inRange(1, kMaxPayloadCeiling);

    binder.optionalSection("reconnect", reconnect);
    binder.optionalSection("queues", queues);
    binder.optionalSection("will", will);
    binder.optionalSection("tls", tls);
    binder.optionalSection("vault", vault);

    // The one check that spans the two halves of this file, and the reason the
    // flag is worth having: a file that both names Vault and keeps a password
    // has one of the two left over, and the reader cannot tell which.
    binder.require(!vault.enabled || password.empty(),
                   "password is set and vault.enabled is true, so the password in this "
                   "file would never be used; take it out, or set vault.enabled to "
                   "false");

    binder.require(password.empty() || !username.empty(),
                   "password is set but username is not; MQTT has no way to send a "
                   "password on its own");

    binder.require(cleanSession || !clientId.empty(),
                   "clean_session is false, which asks the broker to remember this "
                   "client between runs, but there is no client_id for it to remember "
                   "it by");
}

Config Settings::toConfig() const {
    Config config;

    config.host = host;
    config.port = static_cast<std::uint16_t>(port);
    config.clientId = clientId;
    config.username = username;
    config.password = password;
    config.keepAlive = std::chrono::seconds(keepAliveSeconds);
    config.qos = qosFromInt(qos);
    config.retain = retain;
    config.cleanSession = cleanSession;
    config.maxPayloadBytes = static_cast<std::size_t>(maxPayloadBytes);

    config.reconnectMinDelay = std::chrono::milliseconds(reconnect.minDelayMs);
    config.reconnectMaxDelay = std::chrono::milliseconds(reconnect.maxDelayMs);
    config.connectTimeout = std::chrono::milliseconds(reconnect.connectTimeoutMs);

    config.incomingQueueSize = static_cast<std::size_t>(queues.incoming);
    config.offlineQueueSize = static_cast<std::size_t>(queues.offline);

    if (will.enabled) {
        LastWill lastWill;
        lastWill.topic = will.topic;
        lastWill.payload = will.payload;
        // An empty online payload in the file means "publish nothing on
        // connect", which is an empty Optional and not an empty string.
        lastWill.onlinePayload = will.onlinePayload.empty()
                                     ? Optional<std::string>()
                                     : Optional<std::string>(will.onlinePayload);
        lastWill.qos = qosFromInt(will.qos);
        lastWill.retain = will.retain;
        config.will = lastWill;
    }

    // Only when TLS is on: describe() has already refused files with it off, so
    // copying them through would only give Config::validate() a second chance
    // to say the same thing in worse words.
    config.tls.enabled = tls.enabled;
    if (tls.enabled) {
        config.tls.caFile = tls.caFile;
        config.tls.caPath = tls.caPath;
        config.tls.useSystemCaStore = tls.useSystemCaStore;
        config.tls.certFile = tls.certFile;
        config.tls.keyFile = tls.keyFile;
        config.tls.verifyPeer = tls.verifyPeer;
        config.tls.verifyHostname = tls.verifyHostname;
        config.tls.ciphers = tls.ciphers;
        config.tls.tlsVersion = tls.tlsVersion;
    }

    return config;
}

// ---------------------------------------------------------------------------
//  reading a file
// ---------------------------------------------------------------------------

Settings loadSettingsFromFile(const std::string& path) {
    return appconfig::loadFromFile<SettingsFile>(path).mqtt;
}

Settings loadSettingsFromText(const std::string& text, const std::string& source) {
    SettingsFile file;
    appconfig::loadFromTextInto(file, text, source);
    return file.mqtt;
}

std::string sampleSettingsText() { return appconfig::sampleText<SettingsFile>(); }

void saveSampleSettingsToFile(const std::string& path) {
    appconfig::saveSampleToFile<SettingsFile>(path);
}

// ---------------------------------------------------------------------------
//  the password
// ---------------------------------------------------------------------------

Config resolveConfig(const Settings& settings, const CredentialSource& source) {
    Config config = settings.toConfig();

    if (!settings.vault.enabled) {
        // The password is the one in the file, and nothing talks to Vault.
        config.validate();
        return config;
    }

    const Credentials credentials = source ? source(settings.vault)
                                           : fetchCredentialsFromVault(settings.vault);

    // A secret that carries a username overrides the file; one that does not
    // leaves whatever the file said, which is the usual arrangement - the
    // username is not a secret and belongs with the rest of the settings.
    if (!credentials.username.empty()) config.username = credentials.username;
    config.password = credentials.password;

    config.validate();
    return config;
}

std::unique_ptr<Client> makeClientFromFile(const std::string& path) {
    return makeClient(resolveConfig(loadSettingsFromFile(path)));
}

}  // namespace mqttw
