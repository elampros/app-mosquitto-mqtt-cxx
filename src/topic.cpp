#include "mqttw/topic.hpp"

#include "mqttw/error.hpp"

#include <vector>

namespace mqttw {
namespace topic {
namespace {

void say(std::string* reason, const std::string& text) {
    if (reason) *reason = text;
}

// The checks that apply to a topic and to a filter alike.
bool isWellFormed(const std::string& text, const char* what, std::string* reason) {
    if (text.empty()) {
        say(reason, std::string("a ") + what + " cannot be empty");
        return false;
    }
    if (text.size() > kMaxLength) {
        say(reason, std::string("a ") + what + " cannot be longer than 65535 bytes");
        return false;
    }
    if (text.find('\0') != std::string::npos) {
        say(reason, std::string("a ") + what + " cannot contain a NUL byte");
        return false;
    }
    return true;
}

std::vector<std::string> levelsOf(const std::string& text) {
    std::vector<std::string> levels;
    std::string::size_type start = 0;
    for (;;) {
        std::string::size_type slash = text.find('/', start);
        if (slash == std::string::npos) {
            levels.push_back(text.substr(start));
            return levels;
        }
        levels.push_back(text.substr(start, slash - start));
        start = slash + 1;
    }
}

}  // namespace

bool isValidName(const std::string& name, std::string* reason) {
    if (!isWellFormed(name, "topic", reason)) return false;

    if (name.find('+') != std::string::npos || name.find('#') != std::string::npos) {
        say(reason,
            "a topic to publish to cannot contain the wildcards '+' or '#'; those "
            "are only for subscribing");
        return false;
    }
    return true;
}

bool isValidFilter(const std::string& filter, std::string* reason) {
    if (!isWellFormed(filter, "topic filter", reason)) return false;

    const std::vector<std::string> levels = levelsOf(filter);
    for (std::size_t i = 0; i < levels.size(); ++i) {
        const std::string& level = levels[i];

        if (level.find('+') != std::string::npos && level != "+") {
            say(reason,
                "'+' has to be a whole level of a filter, as in \"sensor/+/temp\", "
                "and not part of one");
            return false;
        }
        if (level.find('#') != std::string::npos) {
            if (level != "#") {
                say(reason,
                    "'#' has to be a whole level of a filter, as in \"sensor/#\", and "
                    "not part of one");
                return false;
            }
            if (i + 1 != levels.size()) {
                say(reason,
                    "'#' has to be the last level of a filter: it already stands for "
                    "every level below it");
                return false;
            }
        }
    }
    return true;
}

void requireValidName(const std::string& name) {
    std::string reason;
    if (!isValidName(name, &reason)) {
        throw Error(ErrorKind::Topic, "the topic \"" + name + "\" cannot be used: " + reason);
    }
}

void requireValidFilter(const std::string& filter) {
    std::string reason;
    if (!isValidFilter(filter, &reason)) {
        throw Error(ErrorKind::Topic,
                    "the filter \"" + filter + "\" cannot be used: " + reason);
    }
}

bool matches(const std::string& filter, const std::string& name) {
    if (!isValidFilter(filter, 0)) return false;
    if (!isValidName(name, 0)) return false;

    const std::vector<std::string> filterLevels = levelsOf(filter);
    const std::vector<std::string> nameLevels = levelsOf(name);

    // A topic that begins with '$' belongs to the broker, and a wildcard at the
    // first level is not allowed to reach it. Without this, a program that
    // subscribes to "#" to see everything also subscribes to the broker's own
    // statistics, and then publishes a summary of them, which it reads, and
    // which the broker counts.
    if (!nameLevels.empty() && !nameLevels[0].empty() && nameLevels[0][0] == '$') {
        if (filterLevels[0] == "+" || filterLevels[0] == "#") return false;
    }

    std::size_t f = 0;
    std::size_t n = 0;
    while (f < filterLevels.size()) {
        const std::string& level = filterLevels[f];

        // '#' takes everything that is left, including nothing at all: the
        // specification has "sport/#" match "sport" itself.
        if (level == "#") return true;

        if (n >= nameLevels.size()) return false;

        if (level != "+" && level != nameLevels[n]) return false;

        ++f;
        ++n;
    }
    return n == nameLevels.size();
}

}  // namespace topic
}  // namespace mqttw
