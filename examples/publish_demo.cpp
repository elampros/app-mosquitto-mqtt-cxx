// Publish a message, or one a second until interrupted.
//
//   ./mqttw_publish localhost sensor/42/temp 21.5
//   ./mqttw_publish localhost sensor/42/temp 21.5 --repeat --retain
//
// Note what is not here: no mosquitto.h, no mosquitto_lib_init, no loop to
// pump, no reconnect logic, and nothing to link but mqttw.

#include "mqttw/client.hpp"

#include <csignal>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <memory>
#include <string>
#include <thread>

namespace {

volatile std::sig_atomic_t gInterrupted = 0;

void onSignal(int) { gInterrupted = 1; }

void logLine(mqttw::LogLevel level, const std::string& message) {
    std::clog << "[" << mqttw::toString(level) << "] " << message << "\n";
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 4) {
        std::cerr << "usage: " << argv[0]
                  << " <broker> <topic> <payload>"
                     " [--port N] [--repeat] [--retain] [--qos 0|1|2]\n";
        return 2;
    }

    const std::string host = argv[1];
    const std::string topic = argv[2];
    const std::string payload = argv[3];

    bool repeat = false;
    int port = 0;  // 0 lets mqttw choose 1883, or 8883 with TLS
    mqttw::PublishOptions options;

    for (int i = 4; i < argc; ++i) {
        const std::string argument = argv[i];
        if (argument == "--repeat") {
            repeat = true;
        } else if (argument == "--retain") {
            options.retain = true;
        } else if (argument == "--port" && i + 1 < argc) {
            port = std::atoi(argv[++i]);
        } else if (argument == "--qos" && i + 1 < argc) {
            options.qos = mqttw::qosFromInt(std::atoi(argv[++i]));
        } else {
            std::cerr << "unknown argument: " << argument << "\n";
            return 2;
        }
    }

    std::signal(SIGINT, onSignal);
    std::signal(SIGTERM, onSignal);

    try {
        mqttw::Config config;
        config.host = host;
        config.port = static_cast<std::uint16_t>(port);
        config.clientId = "mqttw-publish";
        config.qos = mqttw::QoS::AtLeastOnce;

        // Keep what is published while the broker is away, rather than losing
        // it: with --repeat this is what makes a restart of the broker
        // invisible to whoever is reading the topic.
        config.offlineQueueSize = 1000;

        std::unique_ptr<mqttw::Client> client = mqttw::makeClient(config);
        client->setLogSink(&logLine);

        std::clog << "mqttw " << mqttw::version() << " over " << client->backendName()
                  << "\n";

        client->start();

        // Nothing here waits for a connection: publish() works before there is
        // one, and the queue takes care of the rest.
        do {
            if (!client->publish(topic, payload, options)) {
                std::clog << "that one did not go out\n";
            }
            if (repeat) std::this_thread::sleep_for(std::chrono::seconds(1));
        } while (repeat && !gInterrupted);

        // A program that publishes and then exits has to say so: publish() does
        // not wait for the broker, and stop() does not either. Without this, a
        // message published in the moment before the first connection came up
        // would be counted as lost on the way out.
        if (!client->waitUntilDrained(std::chrono::seconds(10))) {
            std::clog << "the broker could not be reached in time\n";
        }

        // stop() waits for the goodbye to go out, so the last message is not
        // left in a buffer that the process takes with it.
        client->stop();

        const mqttw::Stats stats = client->stats();
        std::clog << "published " << stats.published << ", queued " << stats.publishQueued
                  << ", dropped " << stats.publishDropped << "\n";
        return 0;
    } catch (const mqttw::Error& error) {
        std::cerr << "mqttw (" << mqttw::toString(error.kind()) << "): " << error.what()
                  << "\n";
        return 1;
    }
}
