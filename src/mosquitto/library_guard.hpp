// mqttw - mosquitto_lib_init(), done once however many clients there are.
//
// libmosquitto has one global initialisation, which has to happen before the
// first mosquitto_new() and must not happen again while any instance is alive,
// and one global cleanup, which must not happen while any is. A program with
// two clients - one for the sensors, one for the control plane - would
// otherwise get it wrong in a way that shows up as a crash at shutdown, in a
// different place every time.
//
// So nobody calls them directly. Every backend holds one of these, the first
// one initialises, and the last one out cleans up.

#ifndef MQTTW_LIBRARY_GUARD_HPP
#define MQTTW_LIBRARY_GUARD_HPP

namespace mqttw {
namespace detail {

class LibraryGuard {
public:
    LibraryGuard();   // throws Error(ErrorKind::Backend) if the library refuses
    ~LibraryGuard();

    LibraryGuard(const LibraryGuard&) = delete;
    LibraryGuard& operator=(const LibraryGuard&) = delete;
};

}  // namespace detail
}  // namespace mqttw

#endif  // MQTTW_LIBRARY_GUARD_HPP
