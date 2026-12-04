#pragma once
namespace ion_str {
inline ion_u64 ion_byte_len(const ion_string& s) { return s.size(); }
inline ion_i32 ion_byte_at(const ion_string& s, ion_u64 i) {
    return i < s.size() ? static_cast<unsigned char>(s[i]) : -1;
}
inline ion_result<ion_string> ion_slice(const ion_string& s, ion_u64 start, ion_u64 end) {
    if (start > end || end > s.size() ||
        (start < s.size() && (s[start] & 192) == 128) ||
        (end < s.size() && (s[end] & 192) == 128)) {
        return ion_error("range", "Invalid UTF-8 byte range");
    }
    return s.substr(start, end - start);
}
inline bool ion_starts_with(const ion_string& s, const ion_string& prefix) {
    return s.compare(0, prefix.size(), prefix) == 0;
}
inline bool ion_ends_with(const ion_string& s, const ion_string& suffix) {
    return suffix.size() <= s.size() && s.compare(s.size() - suffix.size(), suffix.size(), suffix) == 0;
}
inline bool ion_contains(const ion_string& s, const ion_string& needle) {
    return s.find(needle) != ion_string::npos;
}
}
