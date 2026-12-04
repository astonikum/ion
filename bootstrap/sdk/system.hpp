#pragma once
namespace ion_fs {
inline ion_result<ion_string> ion_canonical(const ion_string& path) {
    NativeScope scope;
    ReadResult r{};
    ::ion_canonical(&r, ion_from_bytes(path.data(), path.size()));
    if (r.code) return ion_error(unpack(r.code), unpack(r.message));
    return unpack(r.value);
}
inline ion_result<ion_string> ion_temp_text(const ion_string& data) {
    NativeScope scope;
    ReadResult r{};
    ::ion_temp_text(&r, ion_from_bytes(data.data(), data.size()));
    if (r.code) return ion_error(unpack(r.code), unpack(r.message));
    return unpack(r.value);
}
inline ion_result<ion_string> ion_read_text(const ion_string& path) {
    NativeScope scope;
    ReadResult r{};
    ion_read(&r, ion_from_bytes(path.data(), path.size()));
    if (r.code) return ion_error(unpack(r.code), unpack(r.message));
    return unpack(r.value);
}
}
namespace ion_list {
inline ion_result<ion_string> ion_pop(const ion_strings& s) {
    if (s->empty()) return ion_error("range", "List index out of range");
    auto value = std::move(s->back());
    s->pop_back();
    return value;
}
inline ion_u64 ion_len(const ion_strings& s) { return s->size(); }
inline ion_result<ion_string> ion_get(const ion_strings& s, ion_u64 i) {
    if (i >= s->size()) return ion_error("range", "List index out of range");
    return (*s)[i];
}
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
inline ion_result<ion_i32> run(const ion_strings& args, const ion_string *path) {
    NativeScope scope;
    auto native = ion_list_new();
    for (auto& s : *args) ion_list_push(native, ion_from_bytes(s.data(), s.size()));
    ProcessResult r{};
    if (path) ::ion_run_input(&r, native, ion_from_bytes(path->data(), path->size()));
    else ::ion_run(&r, native);
    if (r.code) return ion_error(unpack(r.code), unpack(r.message));
    return r.value;
}

inline ion_result<ion_i32> ion_run_input(const ion_strings& args, const ion_string& path) {
    return run(args, &path);
}
inline ion_result<ion_i32> ion_run(const ion_strings& args) { return run(args, nullptr); }
}
