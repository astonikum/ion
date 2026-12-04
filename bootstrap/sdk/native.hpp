#pragma once
extern "C" {
struct NativeText;
struct NativeArgs;
struct Status { NativeText *code, *message; };
struct ReadResult { NativeText *code, *message, *value; };
struct ProcessResult { NativeText *code, *message; std::int32_t value; };
void *ion_mark();
void ion_reset(void *);
void ion_init_args(int, char **);
int ion_windows();
NativeArgs *ion_args();
NativeText *ion_from_bytes(const char *, std::size_t);
const char *ion_bytes(NativeText *);
std::uint64_t ion_byte_len(NativeText *);
std::uint64_t ion_args_len(NativeArgs *);
NativeArgs *ion_args_new();
void ion_args_push(NativeArgs *, NativeText *);
void ion_args_get(ReadResult *, NativeArgs *, std::uint64_t);
void ion_canonical(ReadResult *, NativeText *);
void ion_from_scalar(ReadResult *, std::int32_t);
void ion_temp_text(ReadResult *, NativeText *);
void ion_write(Status *, NativeText *, NativeText *);
void ion_append(Status *, NativeText *, NativeText *);
void ion_read_line(ReadResult *);
void ion_print_f(double, int);
void ion_read(ReadResult *, NativeText *);
void ion_run(ProcessResult *, NativeArgs *);
void ion_run_input(ProcessResult *, NativeArgs *, NativeText *);
}
struct NativeScope {
    void *mark = ion_mark();
    ~NativeScope() { ion_reset(mark); }
};
inline ion_string unpack(NativeText *t) {
    return {ion_bytes(t), static_cast<std::size_t>(ion_byte_len(t))};
}
