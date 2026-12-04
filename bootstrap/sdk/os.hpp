#pragma once

template<class T> struct SystemResult { NativeText *code, *message; T value; };

extern "C" {
NativeArgs *ion_byte_array_new();
std::uint64_t ion_byte_array_at(NativeArgs *, std::uint64_t);
std::uint64_t ion_collection_len(NativeArgs *);
void ion_collection_push(NativeArgs *, std::uint64_t, int);
void ion_fs_exists(SystemResult<std::int32_t> *, NativeText *);
void ion_fs_is_file(SystemResult<std::int32_t> *, NativeText *);
void ion_fs_is_dir(SystemResult<std::int32_t> *, NativeText *);
void ion_fs_size(SystemResult<std::uint64_t> *, NativeText *);
void ion_fs_mkdir(Status *, NativeText *);
void ion_fs_mkdir_all(Status *, NativeText *);
void ion_fs_rmdir(Status *, NativeText *);
void ion_fs_remove_file(Status *, NativeText *);
void ion_fs_rename(Status *, NativeText *, NativeText *);
void ion_fs_list_dir(SystemResult<NativeArgs *> *, NativeText *);
void ion_fs_read_bytes(SystemResult<NativeArgs *> *, NativeText *);
void ion_fs_write_bytes(Status *, NativeText *, NativeArgs *);
void ion_fs_append_bytes(Status *, NativeText *, NativeArgs *);
void ion_process_cwd(ReadResult *);
void ion_process_chdir(Status *, NativeText *);
std::uint64_t ion_process_pid();
void ion_process_executable(ReadResult *);
void ion_env_get(ReadResult *, NativeText *);
void ion_env_set(Status *, NativeText *, NativeText *);
void ion_env_unset(Status *, NativeText *);
NativeText *ion_os_platform();
NativeText *ion_os_arch();
std::uint64_t ion_os_cpu_count();
void ion_os_hostname(ReadResult *);
NativeText *ion_path_separator();
NativeText *ion_path_join(NativeText *, NativeText *);
NativeText *ion_path_basename(NativeText *);
NativeText *ion_path_parent(NativeText *);
NativeText *ion_path_extension(NativeText *);
void ion_time_unix_ms(SystemResult<std::int64_t> *);
void ion_time_monotonic_ns(SystemResult<std::uint64_t> *);
void ion_time_sleep_ms(Status *, std::uint64_t);
void ion_io_flush(Status *);
void ion_io_write_error(Status *, NativeText *);
std::int32_t ion_io_is_terminal(std::int32_t);
}

namespace ion_system {
inline ion_u64 pack(ion_u64 value) { return value; }
inline NativeText *pack(const ion_string& text) {
    return ion_from_bytes(text.data(), text.size());
}
inline NativeArgs *pack(const ion_std::ion_arrays<ion_u8>& bytes) {
    auto native = ion_byte_array_new();
    for (auto byte : *bytes) ion_collection_push(native, byte, 0);
    return native;
}
inline ion_strings unpack_strings(NativeArgs *native) {
    auto strings = ion_array::ion_new();
    strings->reserve(ion_args_len(native));
    for (ion_u64 i = 0; i < ion_args_len(native); ++i) {
        ReadResult result{};
        ion_args_get(&result, native, i);
        strings->push_back(unpack(result.value));
    }
    return strings;
}
inline ion_std::ion_arrays<ion_u8> unpack_bytes(NativeArgs *native) {
    auto bytes = ion_array::ion_new<ion_u8>();
    bytes->reserve(ion_collection_len(native));
    for (ion_u64 i = 0; i < ion_collection_len(native); ++i)
        bytes->push_back(static_cast<ion_u8>(ion_byte_array_at(native, i)));
    return bytes;
}

template<class T, class Output, class... Native, class... Args>
ion_result<T> checked(void (*call)(Output *, Native...), const Args&... args) {
    NativeScope scope;
    Output result{};
    call(&result, pack(args)...);
    if (result.code) return ion_error(unpack(result.code), unpack(result.message));
    if constexpr (std::is_void_v<T>) return ion_ok();
    else if constexpr (std::is_same_v<T, ion_string>) return unpack(result.value);
    else if constexpr (std::is_same_v<T, ion_strings>) return unpack_strings(result.value);
    else if constexpr (std::is_same_v<T, ion_std::ion_arrays<ion_u8>>) return unpack_bytes(result.value);
    else return static_cast<T>(result.value);
}

}

namespace ion_fs {
inline ion_result<bool> ion_exists(const ion_string& path) {
    return ion_system::checked<bool>(::ion_fs_exists, path);
}
inline ion_result<bool> ion_is_file(const ion_string& path) {
    return ion_system::checked<bool>(::ion_fs_is_file, path);
}
inline ion_result<bool> ion_is_dir(const ion_string& path) {
    return ion_system::checked<bool>(::ion_fs_is_dir, path);
}
inline ion_result<ion_u64> ion_size(const ion_string& path) {
    return ion_system::checked<ion_u64>(::ion_fs_size, path);
}
inline ion_result<void> ion_mkdir(const ion_string& path) {
    return ion_system::checked<void>(::ion_fs_mkdir, path);
}
inline ion_result<void> ion_mkdir_all(const ion_string& path) {
    return ion_system::checked<void>(::ion_fs_mkdir_all, path);
}
inline ion_result<void> ion_rmdir(const ion_string& path) {
    return ion_system::checked<void>(::ion_fs_rmdir, path);
}
inline ion_result<void> ion_remove_file(const ion_string& path) {
    return ion_system::checked<void>(::ion_fs_remove_file, path);
}
inline ion_result<void> ion_rename(const ion_string& source, const ion_string& target) {
    return ion_system::checked<void>(::ion_fs_rename, source, target);
}
inline ion_result<ion_strings> ion_list_dir(const ion_string& path) {
    return ion_system::checked<ion_strings>(::ion_fs_list_dir, path);
}
inline ion_result<ion_std::ion_arrays<ion_u8>> ion_read_bytes(const ion_string& path) {
    return ion_system::checked<ion_std::ion_arrays<ion_u8>>(::ion_fs_read_bytes, path);
}
inline ion_result<void> ion_write_bytes(const ion_string& path, const ion_std::ion_arrays<ion_u8>& bytes) {
    return ion_system::checked<void>(::ion_fs_write_bytes, path, bytes);
}
inline ion_result<void> ion_append_bytes(const ion_string& path, const ion_std::ion_arrays<ion_u8>& bytes) {
    return ion_system::checked<void>(::ion_fs_append_bytes, path, bytes);
}
}

namespace ion_process {
inline ion_result<ion_string> ion_cwd() {
    return ion_system::checked<ion_string>(::ion_process_cwd);
}
inline ion_result<void> ion_chdir(const ion_string& path) {
    return ion_system::checked<void>(::ion_process_chdir, path);
}
inline ion_u64 ion_pid() {
    return ::ion_process_pid();
}
inline ion_result<ion_string> ion_executable() {
    return ion_system::checked<ion_string>(::ion_process_executable);
}
}

namespace ion_env {
inline ion_result<ion_string> ion_get(const ion_string& name) {
    return ion_system::checked<ion_string>(::ion_env_get, name);
}
inline ion_result<void> ion_set(const ion_string& name, const ion_string& value) {
    return ion_system::checked<void>(::ion_env_set, name, value);
}
inline ion_result<void> ion_unset(const ion_string& name) {
    return ion_system::checked<void>(::ion_env_unset, name);
}
}

namespace ion_os {
inline ion_string ion_platform() {
    NativeScope scope;
    return unpack(::ion_os_platform());
}
inline ion_string ion_arch() {
    NativeScope scope;
    return unpack(::ion_os_arch());
}
inline ion_u64 ion_cpu_count() {
    return ::ion_os_cpu_count();
}
inline ion_result<ion_string> ion_hostname() {
    return ion_system::checked<ion_string>(::ion_os_hostname);
}
}

namespace ion_path {
inline ion_string ion_separator() {
    NativeScope scope;
    return unpack(::ion_path_separator());
}
inline ion_string ion_join(const ion_string& left, const ion_string& right) {
    NativeScope scope;
    return unpack(::ion_path_join(ion_system::pack(left), ion_system::pack(right)));
}
inline ion_string ion_basename(const ion_string& path) {
    NativeScope scope;
    return unpack(::ion_path_basename(ion_system::pack(path)));
}
inline ion_string ion_parent(const ion_string& path) {
    NativeScope scope;
    return unpack(::ion_path_parent(ion_system::pack(path)));
}
inline ion_string ion_extension(const ion_string& path) {
    NativeScope scope;
    return unpack(::ion_path_extension(ion_system::pack(path)));
}
}

namespace ion_time {
inline ion_result<ion_i64> ion_unix_ms() {
    return ion_system::checked<ion_i64>(::ion_time_unix_ms);
}
inline ion_result<ion_u64> ion_monotonic_ns() {
    return ion_system::checked<ion_u64>(::ion_time_monotonic_ns);
}
inline ion_result<void> ion_sleep_ms(ion_u64 duration) {
    return ion_system::checked<void>(::ion_time_sleep_ms, duration);
}
}

namespace ion_io {
inline ion_result<void> ion_flush() {
    return ion_system::checked<void>(::ion_io_flush);
}
inline ion_result<void> ion_write_error(const ion_string& text) {
    return ion_system::checked<void>(::ion_io_write_error, text);
}
inline bool ion_is_terminal(ion_i32 stream) {
    return ::ion_io_is_terminal(stream) != 0;
}
}
