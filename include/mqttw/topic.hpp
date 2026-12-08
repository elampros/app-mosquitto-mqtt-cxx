// mqttw - what MQTT allows a topic to be, and which filter catches which topic.
//
// The library checks every topic a program hands it, rather than letting the
// broker close the connection and leave the reason in its own log. The rules
// are those of MQTT 3.1.1, section 4.7.
//
// https://github.com/elampros/app-mosquitto-mqtt-cxx

#ifndef MQTTW_TOPIC_HPP
#define MQTTW_TOPIC_HPP

#include <string>

namespace mqttw {
namespace topic {

// The longest a topic may be: MQTT writes its length in two bytes.
const std::size_t kMaxLength = 65535;

// A topic a message can be published to: not empty, no '+' and no '#', no NUL
// byte, within kMaxLength.
//
// When it is not valid and `reason` is given, `reason` is set to a sentence
// saying what is wrong with it, suitable for a log line or an error message.
bool isValidName(const std::string& name, std::string* reason = 0);

// A topic filter a program can subscribe with. As a name, except that:
//   '+' stands for exactly one level, and has to be the whole of its level:
//       "sensor/+/temp" is a filter, "sensor/a+/temp" is not
//   '#' stands for this level and every level below it, and has to be the last
//       character, as its own level: "sensor/#", not "sensor/#/temp"
bool isValidFilter(const std::string& filter, std::string* reason = 0);

// Throw Error(ErrorKind::Topic) unless the topic is valid. What publish() and
// subscribe() use, so that the message names the topic and the rule it broke.
void requireValidName(const std::string& name);
void requireValidFilter(const std::string& filter);

// Whether a message published to `name` goes to a subscription made with
// `filter`.
//
// Two rules surprise people, and both are in the specification:
//   "sport/#" matches "sport" itself, not only the levels below it
//   neither '#' nor '+' matches a leading '$', so "#" does not subscribe a
//   program to the broker's own "$SYS/..." statistics
//
// An invalid filter matches nothing; it does not throw.
bool matches(const std::string& filter, const std::string& name);

}  // namespace topic
}  // namespace mqttw

#endif  // MQTTW_TOPIC_HPP
