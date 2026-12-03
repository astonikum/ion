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
