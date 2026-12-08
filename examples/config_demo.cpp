// Everything from a configuration file: the broker, the settings, the password.
//
//   ./mqttw_config --sample > mqtt.json      # a file with every setting in it
//   ./mqttw_config mqtt.json 'sensor/#'
//
// The password comes out of the file, or out of Vault, and which one is a
// single line in the file:
//
//   "vault": { "enabled": false }    -> the password in this file
//   "vault": { "enabled": true,      -> fetched from Vault at startup, and
//              "address": "...",        a password in this file is refused
//              "secret_path": "mqtt/broker" }
//
// Nothing below changes between the two, and nothing below mentions Vault,
// json-c or libmosquitto. That is the whole point of the exercise.

#include "mqttw/json.hpp"
#include "mqttw/settings.hpp"

#include "appconfig/config_error.hpp"

#include <csignal>
#include <iostream>
#include <memory>
#include <string>
#include <thread>

namespace {

volatile std::sig_atomic_t gInterrupted = 0;

void onSignal(int) { gInterrupted = 1; }

void logLine(mqttw::LogLevel level, const std::string& message) {
    if (level == mqttw::LogLevel::Debug) return;  // libmosquitto is talkative
    std::clog << "[" << mqttw::toString(level) << "] " << message << "\n";
}

}  // namespace

int main(int argc, char** argv) {
    if (argc >= 2 && std::string(argv[1]) == "--sample") {
        // Written from the same describe() that reads a file, so it cannot
        // drift out of step with what the program accepts.
        std::cout << mqttw::sampleSettingsText() << "\n";
        return 0;
    }

    if (argc < 2) {
        std::cerr << "usage: " << argv[0] << " <config.json> [<filter>...]\n"
                  << "       " << argv[0] << " --sample\n";
        return 2;
    }

    const std::string configPath = argv[1];
    std::signal(SIGINT, onSignal);
    std::signal(SIGTERM, onSignal);

    try {
        // Reading the file and resolving the password are two steps on purpose:
        // a program that wants to log what it is about to do, or to add to the
        // settings before using them, does it in between.
        const mqttw::Settings settings = mqttw::loadSettingsFromFile(configPath);

        std::clog << "the password comes from "
                  << (settings.vault.enabled ? "Vault" : configPath) << "\n";

        const mqttw::Config config = mqttw::resolveConfig(settings);

        // describe() names the broker, the client id and the user, and never
        // the password - so this is safe in a log file.
        std::clog << "connecting to " << config.describe() << "\n";

        std::unique_ptr<mqttw::Client> client = mqttw::makeClient(config);
        client->setLogSink(&logLine);

        for (int i = 2; i < argc; ++i) {
            const std::string filter = argv[i];
            client->subscribe(
                filter, mqttw::jsonHandler(
                            [filter](const mqttw::Message& message,
                                     const jsonw::JsonValue& json) {
                                std::cout << message.topic << "  (" << filter << ")\n"
                                          << json.toPrettyText() << "\n";
                                std::cout.flush();
                            },
                            [](const mqttw::Message& message) {
                                std::cout << message.topic << "  (not JSON)\n  "
                                          << message.payload << "\n";
                                std::cout.flush();
                            }));
        }

        client->start();

        // Wait for the connection before publishing, because this program's
        // offline queue is whatever the file says and the default is none: with
        // no queue there is nowhere to keep a message published before the
        // first connection, and it would be dropped and counted. A program with
        // "queues": { "offline": 1000 } in its file can publish straight away
        // and let waitUntilDrained() below do the waiting.
        if (!client->waitUntilConnected(std::chrono::seconds(10))) {
            std::clog << "no broker yet; what follows may be dropped\n";
        }

        // One JSON message, so that a single run shows both halves working.
        jsonw::JsonValue hello = jsonw::JsonValue::createEmptyObject();
        hello.setString("client", config.clientId);
        hello.setString("mqttw", mqttw::version());
        hello.setBool("password_from_vault", settings.vault.enabled);
        mqttw::publishJson(*client, "mqttw/hello", hello);

        if (argc > 2) {
            std::clog << "listening; ^C to stop\n";
            while (!gInterrupted) {
                std::this_thread::sleep_for(std::chrono::milliseconds(100));
            }
            std::clog << "\nstopping\n";
        } else {
            client->waitUntilDrained(std::chrono::seconds(10));
        }

        client->stop();

        const mqttw::Stats stats = client->stats();
        std::clog << "published " << stats.published << ", received " << stats.received
                  << ", dropped " << stats.publishDropped << "/" << stats.receiveDropped
                  << "\n";
        return 0;

    } catch (const appconfig::ConfigError& error) {
        // The file, the setting and the problem, which is why appconfig reads
        // the file rather than this library.
        std::cerr << "configuration: " << error.what() << "\n";
        return 1;
    } catch (const mqttw::Error& error) {
        std::cerr << "mqttw (" << mqttw::toString(error.kind()) << "): " << error.what()
                  << "\n";
        return 1;
    }
}
