#pragma once
#include <algorithm>
#include <cmath>
#include <unordered_map>

namespace ion_std {
template<class T> using ion_arrays = std::shared_ptr<std::vector<T>>;

template<class T, class Tag> struct ion_sequence : std::vector<T> {};
struct ion_stack_tag {};
struct ion_heap_tag {};
template<class T> using ion_stacks = std::shared_ptr<ion_sequence<T, ion_stack_tag>>;
template<class T> using ion_heaps = std::shared_ptr<ion_sequence<T, ion_heap_tag>>;
template<class K, class V> using ion_maps = std::shared_ptr<std::unordered_map<K, V>>;
}
using ion_strings = ion_std::ion_arrays<ion_string>;


template<class T> struct ion_identity { using type = T; };
template<class T> using ion_deduced = typename ion_identity<T>::type;

namespace ion_collection {
template<class C> ion_u64 ion_len(const C& c) { return c->size(); }
template<class C> void ion_clear(const C& c) { c->clear(); }
inline ion_failure range_error() { return ion_error("range", "Collection index out of range"); }
template<class T> bool greater(const T& a, const T& b) {
    if constexpr (std::is_floating_point_v<T>) {
        if (std::isnan(a) || std::isnan(b)) return std::isnan(a) && !std::isnan(b);
    }
    return b < a;
}
}

namespace ion_array {
using ion_collection::ion_clear;
using ion_collection::ion_len;
template<class T, std::size_t N> ion_u64 ion_len(const std::array<T, N>&) { return N; }
template<class T = ion_string> ion_std::ion_arrays<T> ion_new() { return std::make_shared<std::vector<T>>(); }
template<class T> void ion_push(const ion_std::ion_arrays<T>& a, const ion_deduced<T>& value) { a->push_back(value); }
template<class T> ion_result<T> ion_get(const ion_std::ion_arrays<T>& a, ion_u64 i) {
    if (i >= a->size()) return ion_collection::range_error();
    return static_cast<T>((*a)[i]);
}
template<class T> ion_result<void> ion_set(const ion_std::ion_arrays<T>& a, ion_u64 i, const ion_deduced<T>& value) {
    if (i >= a->size()) return ion_collection::range_error();
    (*a)[i] = value;
    return ion_ok();
}
template<class T> ion_result<void> ion_insert(const ion_std::ion_arrays<T>& a, ion_u64 i, const ion_deduced<T>& value) {
    if (i > a->size()) return ion_collection::range_error();
    a->insert(a->begin() + i, value);
    return ion_ok();
}
template<class T> ion_result<T> ion_remove(const ion_std::ion_arrays<T>& a, ion_u64 i) {
    if (i >= a->size()) return ion_collection::range_error();
    T value = (*a)[i];
    a->erase(a->begin() + i);
    return value;
}
template<class T> ion_result<T> ion_pop(const ion_std::ion_arrays<T>& a) {
    if (a->empty()) return ion_collection::range_error();
    T value = a->back();
    a->pop_back();
    return value;
}
inline ion_string ion_join(const ion_strings& a, const ion_string& sep) {
    ion_string result;
    for (std::size_t i = 0; i < a->size(); ++i) {
        if (i) result += sep;
        result += (*a)[i];
    }
    return result;
}
}

namespace ion_stack {
using ion_collection::ion_clear;
using ion_collection::ion_len;
template<class T = ion_string> ion_std::ion_stacks<T> ion_new() {
    return std::make_shared<ion_std::ion_sequence<T, ion_std::ion_stack_tag>>();
}
template<class T> void ion_push(const ion_std::ion_stacks<T>& s, const ion_deduced<T>& value) { s->push_back(value); }
template<class T> ion_result<T> ion_peek(const ion_std::ion_stacks<T>& s) {
    if (s->empty()) return ion_collection::range_error();
    return static_cast<T>(s->back());
}
template<class T> ion_result<T> ion_pop(const ion_std::ion_stacks<T>& s) {
    if (s->empty()) return ion_collection::range_error();
    T value = s->back();
    s->pop_back();
    return value;
}
}

namespace ion_heap {
using ion_collection::ion_clear;
using ion_collection::ion_len;
template<class T = ion_string> ion_std::ion_heaps<T> ion_new() {
    return std::make_shared<ion_std::ion_sequence<T, ion_std::ion_heap_tag>>();
}
template<class T> void ion_push(const ion_std::ion_heaps<T>& h, const ion_deduced<T>& value) {
    h->push_back(value);
    std::push_heap(h->begin(), h->end(), ion_collection::greater<T>);
}
template<class T> ion_result<T> ion_peek(const ion_std::ion_heaps<T>& h) {
    if (h->empty()) return ion_collection::range_error();
    return static_cast<T>(h->front());
}
template<class T> ion_result<T> ion_pop(const ion_std::ion_heaps<T>& h) {
    if (h->empty()) return ion_collection::range_error();
    std::pop_heap(h->begin(), h->end(), ion_collection::greater<T>);
    T value = h->back();
    h->pop_back();
    return value;
}
}

namespace ion_map {
using ion_collection::ion_clear;
using ion_collection::ion_len;
template<class K, class V> ion_std::ion_maps<K, V> ion_new() {
    static_assert(std::is_integral_v<K> || std::is_same_v<K, ion_string>, "map key must be a string, integer or bool");
    return std::make_shared<std::unordered_map<K, V>>();
}
template<class K, class V> ion_result<V> ion_get(const ion_std::ion_maps<K, V>& m, const ion_deduced<K>& key) {
    auto entry = m->find(key);
    if (entry == m->end()) return ion_error("not_found", "Map key not found");
    return entry->second;
}
template<class K, class V> void ion_set(const ion_std::ion_maps<K, V>& m, const ion_deduced<K>& key, const ion_deduced<V>& value) {
    m->insert_or_assign(key, value);
}
template<class K, class V> bool ion_has(const ion_std::ion_maps<K, V>& m, const ion_deduced<K>& key) {
    return m->find(key) != m->end();
}
template<class K, class V> bool ion_remove(const ion_std::ion_maps<K, V>& m, const ion_deduced<K>& key) {
    return m->erase(key) != 0;
}
}
