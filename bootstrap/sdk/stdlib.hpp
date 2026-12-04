#pragma once
#include <algorithm>
#include <cmath>

namespace ion_str {
inline ion_result<ion_string> ion_from_scalar(ion_i32 cp) {
    NativeScope scope;
    ReadResult r{};
    ::ion_from_scalar(&r, cp);
    if (r.code) return ion_error(unpack(r.code), unpack(r.message));
    return unpack(r.value);
}
inline ion_u64 ion_len(const ion_string& s) {
    return std::count_if(s.begin(), s.end(), [](unsigned char c) { return (c & 192) != 128; });
}
}
namespace ion_fs {
inline ion_result<void> write(const ion_string& path, const ion_string& text, bool append) {
    NativeScope scope;
    Status r{};
    (append ? ion_append : ion_write)(&r, ion_from_bytes(path.data(), path.size()),
                                      ion_from_bytes(text.data(), text.size()));
    if (r.code) return ion_error(unpack(r.code), unpack(r.message));
    return ion_ok();
}
inline ion_result<void> ion_write_text(const ion_string& path, const ion_string& text) {
    return write(path, text, false);
}
inline ion_result<void> ion_append_text(const ion_string& path, const ion_string& text) {
    return write(path, text, true);
}
}

namespace ion_io {
template<class T> void ion_print(const T& value) { std::cout << value; }
inline void ion_print(bool value) { std::cout << (value ? "true" : "false"); }
inline void ion_print(ion_u8 value) { std::cout << +value; }
inline void ion_print(ion_i8 value) { std::cout << +value; }
inline void ion_print(float value) { ion_print_f(value, 9); }
inline void ion_print(double value) { ion_print_f(value, 17); }
template<class T> void ion_println(const T& value) { ion_print(value); std::cout << '\n'; }
inline ion_result<ion_string> ion_read_line() {
    NativeScope scope;
    ReadResult r{};
    ::ion_read_line(&r);
    if (r.code) return ion_error(unpack(r.code), unpack(r.message));
    return unpack(r.value);
}
}

namespace ion_math {
template<class T> T ion_abs(T n) {
    if constexpr (std::is_floating_point_v<T>) return std::fabs(n);
    else if constexpr (std::is_signed_v<T>) return n < 0 ? static_cast<T>(0 - static_cast<std::make_unsigned_t<T>>(n)) : n;
    else return n;
}
template<class T> T ion_min(T a, T b) { return std::min(a, b); }
template<class T> T ion_max(T a, T b) { return std::max(a, b); }
template<class T> T ion_floor(T n) { return std::floor(n); }
template<class T> T ion_ceil(T n) { return std::ceil(n); }
template<class T> T ion_sqrt(T n) { return std::sqrt(n); }
}
