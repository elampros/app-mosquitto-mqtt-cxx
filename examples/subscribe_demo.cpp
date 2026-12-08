// Print everything that arrives on a filter, until interrupted.
//
//   ./mqttw_subscribe localhost 'sensor/#'
//   ./mqttw_subscribe localhost 'sensor/+/temp' --status demo/status
//
// Takes more than one filter, so the two handlers below show what the
// dispatcher does: each message goes to every handler whose filter matches it,
// on one thread, in the order the messages arrived.

#include "mqttw/client.hpp"

#include <csignal>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <memory>
#include <string>
#include <thread>
#include <vector>

namespace {

volatile std::sig_atomic_t gInterrupted = 0;

void onSignal(int) { gInterrupted = 1; }

void logLine(mqttw::LogLevel level, const std::string& message) {
    if (level == mqttw::LogLevel::Debug) return;  // libmosquitto is talkative
    std::clog << "[" << mqttw::toString(level) << "] " << message << "\n";
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 3) {
        std::cerr << "usage: " << argv[0]
                  << " <broker> <filter> [<filter>...]"
                     " [--port N] [--status <topic>]\n";
        return 2;
    }

    const std::string host = argv[1];
    std::vector<std::string> filters;
    std::string statusTopic;
    int port = 0;  // 0 lets mqttw choose 1883, or 8883 with TLS

    for (int i = 2; i < argc; ++i) {
        const std::string argument = argv[i];
        if (argument == "--status" && i + 1 < argc) {
            statusTopic = argv[++i];
        } else if (argument == "--port" && i + 1 < argc) {
            port = std::atoi(argv[++i]);
        } else {
            filters.push_back(argument);
        }
    }
    if (filters.empty()) {
        std::cerr << "no filter to subscribe to\n";
        return 2;
    }

    std::signal(SIGINT, onSignal);
    std::signal(SIGTERM, onSignal);

    try {
        mqttw::Config config;
        config.host = host;
        config.port = static_cast<std::uint16_t>(port);
        config.clientId = "mqttw-subscribe";
        config.qos = mqttw::QoS::AtLeastOnce;

        // With a status topic, anyone can see whether this program is running -
        // including when it is killed, which it cannot report itself.
        if (!statusTopic.empty()) {
            mqttw::LastWill will;
            will.topic = statusTopic;
            config.will = will;
        }

        std::unique_ptr<mqttw::Client> client = mqttw::makeClient(config);
        client->setLogSink(&logLine);

        // Subscribe first, start second: then nothing published between the two
        // can be missed.
        for (std::size_t i = 0; i < filters.size(); ++i) {
            const std::string filter = filters[i];
            client->subscribe(filter, [filter](const mqttw::Message& message) {
                std::cout << message.topic << "  (" << filter << ")"
                          << (message.retained ? " [retained]" : "") << "\n  "
                          << message.payload << "\n";
                std::cout.flush();
            });
        }

        client->start();
        std::clog << "listening; ^C to stop\n";

        while (!gInterrupted) std::this_thread::sleep_for(std::chrono::milliseconds(100));

        std::clog << "\nstopping\n";
        client->stop();

        const mqttw::Stats stats = client->stats();
        std::clog << "received " << stats.received << ", dropped " << stats.receiveDropped
                  << ", handler errors " << stats.handlerErrors << "\n";
        return 0;
    } catch (const mqttw::Error& error) {
        std::cerr << "mqttw (" << mqttw::toString(error.kind()) << "): " << error.what()
                  << "\n";
        return 1;
    }
}
