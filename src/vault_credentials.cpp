// mqttw - the one file that knows what app-vault-cxx is.
//
// Same arrangement as src/mosquitto/: nothing above this line includes a vault
// header, no vault type appears in anything this library installs, and
// app-vault-cxx is linked PRIVATE. A program that uses mqttw catches
// mqttw::Error whether its password came out of a file or out of Vault, and
// cannot tell from its own code which of the two happened - because which one
// it was is a line in a configuration file and not a property of the program.
//
// About the password and std::string: it arrives here in a vault::SecureString,
// which wipes itself, and leaves in a plain std::string. That is not an
// oversight. libmosquitto wants a const char* it can keep, so the password ends
// up in a plain buffer whatever this file does, and pretending otherwise would
// be theatre. What this file does do is hold it for as short a time as it can
// and never put it in a log line or an exception message.

#include "mqttw/settings.hpp"

#include "mqttw/error.hpp"

#include "vault/auth.hpp"
#include "vault/client.hpp"
#include "vault/config.hpp"
#include "vault/error.hpp"
#include "vault/secret.hpp"

#include <cstdlib>
#include <fstream>
#include <sstream>
#include <string>

namespace mqttw {
namespace {

std::string trimmed(const std::string& text) {
    const char* whitespace = " \t\r\n";
    const std::string::size_type first = text.find_first_not_of(whitespace);
    if (first == std::string::npos) return std::string();
    const std::string::size_type last = text.find_last_not_of(whitespace);
    return text.substr(first, last - first + 1);
}

// A credential on disk, which is how a Vault agent, a systemd unit and a
// Kubernetes secret all deliver one. The file is named in the error, its
// contents never are.
std::string readCredentialFile(const std::string& path, const char* what) {
    std::ifstream file(path.c_str());
    if (!file) {
        throw Error(ErrorKind::Credentials, std::string("cannot open the ") + what +
                                                " file \"" + path + "\" for reading");
    }
    std::ostringstream contents;
    contents << file.rdbuf();
    if (file.bad()) {
        throw Error(ErrorKind::Credentials,
                    std::string("cannot read the ") + what + " file \"" + path + "\"");
    }

    const std::string value = trimmed(contents.str());
    if (value.empty()) {
        throw Error(ErrorKind::Credentials,
                    std::string("the ") + what + " file \"" + path + "\" is empty");
    }
    return value;
}

const char* environmentValue(const char* name) {
    const char* value = std::getenv(name);
    return (value && *value) ? value : 0;
}

vault::Config vaultConfigFrom(const VaultSettings& settings) {
    // Start from Vault's own environment - VAULT_ADDR, VAULT_NAMESPACE,
    // VAULT_CACERT, as the official CLI reads them - so that a development
    // shell that already works with `vault kv get` works here with nothing in
    // the file but `"enabled": true`.
    vault::Config config = vault::Config::fromEnvironment();

    if (!settings.address.empty()) config.address = settings.address;
    if (!settings.vaultNamespace.empty()) config.vaultNamespace = settings.vaultNamespace;
    if (!settings.kvMount.empty()) config.kvMount = settings.kvMount;
    if (!settings.caFile.empty()) config.http.tls.caBundlePath = settings.caFile;

    // The file wins over the environment here, in both directions. Honouring
    // VAULT_SKIP_VERIFY behind the back of a file that says verify_peer is true
    // would mean an environment variable could quietly turn off certificate
    // checking for a service that asked for it.
    config.http.tls.verifyPeer = settings.verifyPeer;
    config.http.tls.verifyHostname = settings.verifyPeer;

    if (config.address.empty()) {
        throw Error(ErrorKind::Credentials,
                    "no Vault address: set mqtt.vault.address in the configuration "
                    "file, or VAULT_ADDR in the environment");
    }
    return config;
}

std::unique_ptr<vault::AuthMethod> authMethodFrom(const VaultSettings& settings) {
    if (settings.authMethod == "approle") {
        std::string secretId = settings.secretId;
        if (secretId.empty() && !settings.secretIdFile.empty()) {
            secretId = readCredentialFile(settings.secretIdFile, "secret_id");
        }
        if (secretId.empty()) {
            // Neither was in the file, so the environment is where a Vault
            // agent or a systemd unit will have left it.
            if (const char* value = environmentValue("VAULT_SECRET_ID")) {
                secretId = value;
            } else if (const char* path = environmentValue("VAULT_SECRET_ID_FILE")) {
                secretId = readCredentialFile(path, "secret_id");
            } else {
                throw Error(ErrorKind::Credentials,
                            "no AppRole secret_id: set mqtt.vault.secret_id_file in the "
                            "configuration file, or VAULT_SECRET_ID_FILE in the "
                            "environment");
            }
        }
        return std::unique_ptr<vault::AuthMethod>(
            new vault::AppRoleAuth(settings.roleId, secretId, settings.approleMount));
    }

    std::string token = settings.token;
    if (token.empty() && !settings.tokenFile.empty()) {
        token = readCredentialFile(settings.tokenFile, "token");
    }
    if (!token.empty()) {
        return std::unique_ptr<vault::AuthMethod>(new vault::TokenAuth(token));
    }

    // VAULT_TOKEN, and then ~/.vault-token, which is where `vault login` puts
    // it. Throws when there is neither.
    std::unique_ptr<vault::TokenAuth> fromEnvironment = vault::TokenAuth::fromEnvironment();
    if (!fromEnvironment) {
        throw Error(ErrorKind::Credentials,
                    "no Vault token: set mqtt.vault.token_file in the configuration "
                    "file, or VAULT_TOKEN in the environment, or run `vault login`");
    }
    return std::unique_ptr<vault::AuthMethod>(fromEnvironment.release());
}

}  // namespace

Credentials fetchCredentialsFromVault(const VaultSettings& settings) {
    if (settings.secretPath.empty()) {
        throw Error(ErrorKind::Credentials,
                    "no secret path: set mqtt.vault.secret_path to the KV v2 path that "
                    "holds the broker's password");
    }
    if (settings.passwordKey.empty()) {
        throw Error(ErrorKind::Credentials,
                    "no password key: set mqtt.vault.password_key to the field of the "
                    "secret the password is in");
    }

    try {
        vault::Client client(vaultConfigFrom(settings), authMethodFrom(settings));

        const vault::Optional<vault::Secret> secret = client.kvGet(settings.secretPath);
        if (!secret.hasValue()) {
            throw Error(ErrorKind::Credentials,
                        "Vault has no secret at \"" + settings.kvMount + "/" +
                            settings.secretPath +
                            "\". Check the path and the mount, and that this token's "
                            "policy can read it");
        }

        const vault::Optional<vault::SecureString> password =
            secret.value().get(settings.passwordKey);
        if (!password.hasValue()) {
            throw Error(ErrorKind::Credentials,
                        "the secret at \"" + settings.secretPath + "\" has no field \"" +
                            settings.passwordKey + "\"");
        }

        Credentials credentials;
        credentials.password = password.value().reveal();

        // The username is optional on purpose: it is not a secret, and it
        // usually stays in the configuration file next to the host. A secret
        // that happens to carry one overrides the file.
        if (!settings.usernameKey.empty()) {
            const vault::Optional<vault::SecureString> username =
                secret.value().get(settings.usernameKey);
            if (username.hasValue()) credentials.username = username.value().reveal();
        }

        return credentials;
    } catch (const Error&) {
        // Already ours, and already says what to do about it.
        throw;
    } catch (const vault::Error& error) {
        // app-vault-cxx stops here. Its messages are good and none of them
        // carries secret material, so they are passed on - but as this
        // library's exception, so that a program has one type to catch and
        // never has to name app-vault-cxx to build against mqttw.
        throw Error(ErrorKind::Credentials,
                    std::string("could not get the broker's password from Vault (") +
                        vault::toString(error.kind()) + "): " + error.what());
    } catch (const std::exception& error) {
        throw Error(ErrorKind::Credentials,
                    std::string("could not get the broker's password from Vault: ") +
                        error.what());
    }
}

}  // namespace mqttw
