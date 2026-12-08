#include "library_guard.hpp"

#include "mqttw/error.hpp"

#include <mosquitto.h>

#include <mutex>

namespace mqttw {
namespace detail {
namespace {

std::mutex& guardMutex() {
    // A function-local static, so it is alive before any backend is built and
    // is not destroyed before the last one is gone.
    static std::mutex mutex;
    return mutex;
}

int& guardCount() {
    static int count = 0;
    return count;
}

}  // namespace

LibraryGuard::LibraryGuard() {
    std::lock_guard<std::mutex> lock(guardMutex());
    if (guardCount() == 0) {
        const int rc = mosquitto_lib_init();
        if (rc != MOSQ_ERR_SUCCESS) {
            throw Error(ErrorKind::Backend, "mosquitto_lib_init() failed", rc);
        }
    }
    ++guardCount();
}

LibraryGuard::~LibraryGuard() {
    std::lock_guard<std::mutex> lock(guardMutex());
    if (--guardCount() == 0) {
        mosquitto_lib_cleanup();
    }
}

}  // namespace detail
}  // namespace mqttw
