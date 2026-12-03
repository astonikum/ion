#pragma once
#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif
#include <array>
#include <cstdint>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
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
using ion_strings = std::shared_ptr<std::vector<ion_string>>;
#include "sdk/result.hpp"

#include "sdk/text_list.hpp"
#include "sdk/native.hpp"
#include "sdk/system.hpp"
#include "sdk/stdlib.hpp"

#ifdef ION_COMPILER
ion_result<ion_i32> ion_run_cli();
#else
ion_i32 ion_main();
#endif
int main(int argc, char **argv) {
    ion_init_args(argc, argv);
#ifdef _WIN32
    _setmode(_fileno(stdout), _O_BINARY);
#endif
    try {
#ifdef ION_COMPILER
        return ~ion_run_cli();
#else
        return ion_main();
#endif
    } catch (const ion_failure& error) {
        std::cerr << error.ion_message << '\n';
        return 1;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
