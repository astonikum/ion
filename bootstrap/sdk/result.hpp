#pragma once
#include <variant>

struct ion_failure {
    ion_string ion_code, ion_message;
};
inline ion_failure ion_error(ion_string message) { return {"error", std::move(message)}; }
inline ion_failure ion_error(ion_string code, ion_string message) {
    return {std::move(code), std::move(message)};
}
inline ion_failure ion_error(ion_failure err) { return err; }
inline std::monostate ion_ok() { return {}; }
template<class T> T ion_ok(T value) { return value; }

template<class T> class ion_result {
    using Payload = std::conditional_t<std::is_void_v<T>, std::monostate, T>;
    std::variant<Payload, ion_failure> data;
public:
    ion_result(Payload value) : data(std::move(value)) {}
    ion_result(ion_failure error) : data(std::move(error)) {}
    bool succeeded() const { return data.index() == 0; }
    const ion_failure& error() const { return std::get<ion_failure>(data); }
    Payload operator~() const {
        if (!succeeded()) throw error();
        return std::get<Payload>(data);
    }
};
template<class T> int ion_selector(const ion_result<T>& value) { return value.succeeded(); }
template<class T> T ion_selector(T value) { return value; }
