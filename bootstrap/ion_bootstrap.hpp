#pragma once
#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif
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
template<class T> using ion_result = T;
template<class T> T ion_ok(T value) { return value; }
struct ion_failure {
    ion_string message;
    template<class T> operator T() const { throw std::runtime_error(message); }
};
inline ion_failure ion_error(ion_string message) { return {std::move(message)}; }

namespace ion_str {
inline ion_u64 ion_byte_len(const ion_string& s) { return s.size(); }
inline ion_i32 ion_byte_at(const ion_string& s, ion_u64 i) {
    return i < s.size() ? static_cast<unsigned char>(s[i]) : -1;
}
inline ion_string ion_slice(const ion_string& s, ion_u64 start, ion_u64 end) {
    if (start > end || end > s.size() ||
        (start < s.size() && (s[start] & 192) == 128) ||
        (end < s.size() && (s[end] & 192) == 128)) {
        return ion_error("invalid byte range");
    }
    return s.substr(start, end - start);
}
}
namespace ion_list {
inline ion_strings ion_new() { return std::make_shared<std::vector<ion_string>>(); }
inline void ion_push(const ion_strings& items, const ion_string& s) { items->push_back(s); }
inline ion_string ion_join(const ion_strings& items, const ion_string& sep) {
    ion_string result;
    for (std::size_t i = 0; i < items->size(); ++i) {
        if (i) result += sep;
        result += (*items)[i];
    }
    return result;
}
}

extern "C" {
struct NativeText;
struct NativeList;
struct ReadResult { NativeText *code, *message, *value; };
struct ProcessResult { NativeText *code, *message; std::int32_t value; };
void *ion_mark();
void ion_reset(void *);
void ion_init_args(int, char **);
int ion_windows();
NativeList *ion_args();
NativeText *ion_from_bytes(const char *, std::size_t);
const char *ion_bytes(NativeText *);
std::uint64_t ion_byte_len(NativeText *);
std::uint64_t ion_list_len(NativeList *);
NativeList *ion_list_new();
void ion_list_push(NativeList *, NativeText *);
void ion_list_get(ReadResult *, NativeList *, std::uint64_t);
void ion_temp_text(ReadResult *, NativeText *);
void ion_read(ReadResult *, NativeText *);
void ion_run_input(ProcessResult *, NativeList *, NativeText *);
}
struct NativeScope {
    void *mark = ion_mark();
    ~NativeScope() { ion_reset(mark); }
};
inline ion_string unpack(NativeText *t) {
    return {ion_bytes(t), static_cast<std::size_t>(ion_byte_len(t))};
}
namespace ion_fs {
inline ion_string ion_temp_text(const ion_string& data) {
    NativeScope scope;
    ReadResult r{};
    ::ion_temp_text(&r, ion_from_bytes(data.data(), data.size()));
    if (r.code) throw std::runtime_error(unpack(r.message));
    return unpack(r.value);
}
inline ion_string ion_read_text(const ion_string& path) {
    NativeScope scope;
    ReadResult r{};
    ion_read(&r, ion_from_bytes(path.data(), path.size()));
    if (r.code) throw std::runtime_error(unpack(r.message));
    return unpack(r.value);
}
}
namespace ion_list {
inline ion_string ion_pop(const ion_strings& s) {
    if (s->empty()) throw std::runtime_error("List index out of range");
    auto value = std::move(s->back());
    s->pop_back();
    return value;
}
inline ion_u64 ion_len(const ion_strings& s) { return s->size(); }
inline ion_string ion_get(const ion_strings& s, ion_u64 i) { return s->at(i); }
}
namespace ion_process {
inline bool ion_windows() { return ::ion_windows() != 0; }
inline ion_strings ion_args() {
    NativeScope scope;
    NativeList *native = ::ion_args();
    auto args = ion_list::ion_new();
    for (ion_u64 i = 0; i < ion_list_len(native); ++i) {
        ReadResult r{};
        ion_list_get(&r, native, i);
        args->push_back(unpack(r.value));
    }
    return args;
}
inline ion_i32 ion_run_input(const ion_strings& args, const ion_string& path) {
    NativeScope scope;
    auto native = ion_list_new();
    for (auto& s : *args) ion_list_push(native, ion_from_bytes(s.data(), s.size()));
    ProcessResult r{};
    ::ion_run_input(&r, native, ion_from_bytes(path.data(), path.size()));
    if (r.code) throw std::runtime_error(unpack(r.message));
    return r.value;
}
}
namespace ion_io {
template<class T> void ion_print(const T& value) { std::cout << value; }
template<class T> void ion_println(const T& value) { std::cout << value << '\n'; }
}

#ifdef ION_COMPILER
ion_i32 ion_run_cli();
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
        return ion_run_cli();
#else
        return ion_main();
#endif
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
