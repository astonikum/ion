#pragma once
#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif
#include <array>
#include <cstdint>
#include <functional>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

using namespace std::string_literals;
using ion_i8 = std::int8_t;
using ion_i16 = std::int16_t;
using ion_i32 = std::int32_t;
using ion_i64 = std::int64_t;
using ion_u8 = std::uint8_t;
using ion_u16 = std::uint16_t;
using ion_u32 = std::uint32_t;
using ion_u64 = std::uint64_t;
using ion_f32 = float;
using ion_f64 = double;
using ion_string = std::string;
#include "sdk/result.hpp"

#include "sdk/collections.hpp"
#include "sdk/strings.hpp"
#include "sdk/native.hpp"
#include "sdk/os.hpp"
#include "sdk/system.hpp"
#include "sdk/stdlib.hpp"

namespace ion_std {
namespace ion_time = ::ion_time;
namespace ion_path = ::ion_path;
namespace ion_os = ::ion_os;
namespace ion_env = ::ion_env;
namespace ion_array = ::ion_array;
namespace ion_fs = ::ion_fs;
namespace ion_heap = ::ion_heap;
namespace ion_io = ::ion_io;
namespace ion_map = ::ion_map;
namespace ion_math = ::ion_math;
namespace ion_process = ::ion_process;
namespace ion_stack = ::ion_stack;
namespace ion_str = ::ion_str;
}

template<class T> struct ion_range {
    struct iterator {
        T value;
        T operator*() const { return value; }
        void operator++() { ++value; }
        bool operator!=(const iterator& other) const { return value != other.value; }
    };

    T first, last;
    iterator begin() const { return {first < last ? first : last}; }
    iterator end() const { return {last}; }

    ion_range until(T stop) const {
        static_assert(std::is_integral_v<T> && !std::is_same_v<T, bool>, "range requires an integer");
        return {first, stop};
    }
};

template<class T> ion_range<T> ion_foreach(T first) { return {first, first}; }

template<class T, std::size_t N>
auto ion_foreach(const std::array<T, N>& items) { return std::cref(items); }
template<class T, std::size_t N>
void ion_foreach(const std::array<T, N>&&) = delete;

ion_i32 ion_main();
int main(int argc, char **argv) {
    ion_init_args(argc, argv);
#ifdef _WIN32
    _setmode(_fileno(stdout), _O_BINARY);
#endif
    try {
        return ion_main();
    } catch (const ion_failure& error) {
        std::cerr << error.ion_message << '\n';
        return 1;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
