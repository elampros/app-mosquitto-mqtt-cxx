// mqttw - C++11 stand-ins for facilities that only arrived in C++14/17.
//
// Deliberately minimal: just enough for this library's public API. The whole
// library is C++11 because it has to build with the stock compiler of CentOS 7,
// which is gcc 4.8.5 - no std::optional, no std::make_unique, no string_view.
//
// https://github.com/elampros/app-mosquitto-mqtt-cxx

#ifndef MQTTW_COMPAT_HPP
#define MQTTW_COMPAT_HPP

#include <memory>
#include <new>
#include <stdexcept>
#include <utility>

namespace mqttw {

// std::make_unique is C++14.
template <typename T, typename... Args>
std::unique_ptr<T> makeUnique(Args&&... args) {
    return std::unique_ptr<T>(new T(std::forward<Args>(args)...));
}

// Minimal std::optional substitute. Stores T inline, no heap allocation.
//
// The conversion from T is deliberately implicit, so that a setting reads the
// way it would with std::optional:
//
//   config.will = will;          // an optional section that is present
//   options.qos = QoS::AtLeastOnce;
template <typename T>
class Optional {
public:
    Optional() : has_(false) {}
    Optional(const T& value) : has_(true) { construct(value); }

    Optional(const Optional& other) : has_(other.has_) {
        if (has_) construct(*other.ptr());
    }

    Optional& operator=(const Optional& other) {
        if (this != &other) {
            reset();
            if (other.has_) {
                construct(*other.ptr());
                has_ = true;
            }
        }
        return *this;
    }

    ~Optional() { reset(); }

    bool hasValue() const { return has_; }
    explicit operator bool() const { return has_; }

    const T& value() const {
        if (!has_) throw std::logic_error("mqttw::Optional::value() on an empty optional");
        return *ptr();
    }

    T& value() {
        if (!has_) throw std::logic_error("mqttw::Optional::value() on an empty optional");
        return *ptr();
    }

    T valueOr(const T& fallback) const { return has_ ? *ptr() : fallback; }

    const T* operator->() const { return &value(); }
    T* operator->() { return &value(); }
    const T& operator*() const { return value(); }
    T& operator*() { return value(); }

    void reset() {
        if (has_) {
            ptr()->~T();
            has_ = false;
        }
    }

private:
    void construct(const T& value) { new (storage_) T(value); }
    T* ptr() { return reinterpret_cast<T*>(storage_); }
    const T* ptr() const { return reinterpret_cast<const T*>(storage_); }

    bool has_;
    alignas(T) unsigned char storage_[sizeof(T)];
};

}  // namespace mqttw

#endif  // MQTTW_COMPAT_HPP
