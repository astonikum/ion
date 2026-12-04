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
template<class T> T ion_min(T a, T b) { return a < b ? a : b; }
template<class T> T ion_max(T a, T b) { return a < b ? b : a; }
template<class T> T ion_clamp(T x, T low, T high) { return ion_min(ion_max(x, low), high); }

#define ION_MATH_1(name) \
    template<class T> T ion_##name(T x) { \
        static_assert(std::is_floating_point_v<T>, "math function requires f32 or f64"); \
        return std::name(x); \
    }
#define ION_MATH_2(name) \
    template<class T> T ion_##name(T x, T y) { \
        static_assert(std::is_floating_point_v<T>, "math function requires f32 or f64"); \
        return std::name(x, y); \
    }
ION_MATH_1(sqrt)
ION_MATH_1(cbrt)
ION_MATH_1(exp)
ION_MATH_1(exp2)
ION_MATH_1(expm1)
ION_MATH_1(log)
ION_MATH_1(log2)
ION_MATH_1(log10)
ION_MATH_1(log1p)
ION_MATH_1(sin)
ION_MATH_1(cos)
ION_MATH_1(tan)
ION_MATH_1(asin)
ION_MATH_1(acos)
ION_MATH_1(atan)
ION_MATH_1(sinh)
ION_MATH_1(cosh)
ION_MATH_1(tanh)
ION_MATH_1(asinh)
ION_MATH_1(acosh)
ION_MATH_1(atanh)
ION_MATH_1(floor)
ION_MATH_1(ceil)
ION_MATH_1(trunc)
ION_MATH_1(round)
ION_MATH_1(erf)
ION_MATH_1(erfc)
ION_MATH_1(tgamma)
ION_MATH_1(lgamma)
ION_MATH_2(pow)
ION_MATH_2(hypot)
ION_MATH_2(atan2)
ION_MATH_2(fmod)
ION_MATH_2(remainder)
ION_MATH_2(copysign)
ION_MATH_2(fdim)
ION_MATH_2(nextafter)
#undef ION_MATH_1
#undef ION_MATH_2

template<class T> T ion_fma(T x, T y, T z) {
    static_assert(std::is_floating_point_v<T>, "math function requires f32 or f64");
    return std::fma(x, y, z);
}
inline ion_f64 ion_pi() { return 3.141592653589793; }
inline ion_f64 ion_tau() { return 6.283185307179586; }
inline ion_f64 ion_e() { return 2.718281828459045; }

#define ION_PREDICATE(name, native) \
    template<class T> bool ion_##name(T x) { \
        static_assert(std::is_floating_point_v<T>, "math function requires f32 or f64"); \
        return std::native(x); \
    }
ION_PREDICATE(is_nan, isnan)
ION_PREDICATE(is_inf, isinf)
ION_PREDICATE(is_finite, isfinite)
ION_PREDICATE(sign_bit, signbit)
#undef ION_PREDICATE
}
