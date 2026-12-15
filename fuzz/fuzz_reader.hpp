#pragma once
//
// Shared libFuzzer body for zerialize's readers: every protocol's Deserializer
// is fed arbitrary bytes and then exercised through the whole public Reader
// surface, the generic translate() bridge, and the columnar helpers.
//
// Only std::exception is treated as a graceful rejection. Anything else -
// a sanitizer report, a crash, a timeout, a huge allocation, or a failed
// FUZZ_CHECK - is a finding.
//
#include <zerialize/zerialize.hpp>
#include <zerialize/protocols/json.hpp>
#include <zerialize/protocols/msgpack.hpp>
#include <zerialize/protocols/flex.hpp>
#include <zerialize/protocols/beve.hpp>

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <span>
#include <string>
#include <string_view>

namespace zfuzz {

#define FUZZ_CHECK(cond, what)                                                  \
    do {                                                                        \
        if (!(cond)) {                                                          \
            std::fprintf(stderr, "FUZZ_CHECK failed: %s (%s:%d)\n", what,       \
                         __FILE__, __LINE__);                                   \
            std::abort();                                                       \
        }                                                                       \
    } while (0)

// Nesting is bounded so the harness itself never runs out of stack; the
// readers and translate() are exercised separately on whatever depth the
// input has.
inline constexpr int kMaxWalkDepth = 64;

// Flex looks keys up by binary search, so a map whose keys are not sorted
// (the verifier doesn't check order) lists keys that contains() then misses;
// glaze's lazy BEVE reader can likewise report a key it cannot find again in
// a malformed object. Neither is a memory-safety problem, so for those two
// the mapKeys()/contains() agreement check is skipped.
template<class V>
inline constexpr bool kStrictKeys = true;
template<> inline constexpr bool kStrictKeys<zerialize::flex::FlexDeserializer> = false;
template<> inline constexpr bool kStrictKeys<zerialize::flex::FlexValue> = false;
template<> inline constexpr bool kStrictKeys<zerialize::BeveDeserializer> = false;

template<class V>
void walk(const V& v, int depth) {
    if (depth > kMaxWalkDepth) return;

    // Each predicate must be callable on any value, and the accessor that
    // matches it must not misbehave.
    const bool is_null = v.isNull();
    const bool is_bool = v.isBool();
    const bool is_int = v.isInt();
    const bool is_uint = v.isUInt();
    const bool is_float = v.isFloat();
    const bool is_string = v.isString();
    const bool is_blob = v.isBlob();
    const bool is_map = v.isMap();
    const bool is_array = v.isArray();
    (void)is_null;

    auto attempt = [](auto&& fn) {
        try { fn(); } catch (const std::exception&) {}
    };

    if (is_bool) attempt([&] { (void)v.asBool(); });
    if (is_int || is_uint) {
        attempt([&] { (void)v.asInt8(); });
        attempt([&] { (void)v.asInt16(); });
        attempt([&] { (void)v.asInt32(); });
        attempt([&] { (void)v.asInt64(); });
        attempt([&] { (void)v.asUInt8(); });
        attempt([&] { (void)v.asUInt16(); });
        attempt([&] { (void)v.asUInt32(); });
        attempt([&] { (void)v.asUInt64(); });
    }
    if (is_float || is_int || is_uint) {
        attempt([&] { (void)v.asFloat(); });
        attempt([&] { (void)v.asDouble(); });
    }
    if (is_string) {
        attempt([&] {
            std::string s = v.asString();
            std::string_view sv = v.asStringView();
            FUZZ_CHECK(s == sv, "asString() != asStringView()");
        });
    }
    if (is_blob) {
        attempt([&] {
            auto b = v.asBlob();
            volatile std::size_t sum = 0;
            for (std::size_t i = 0; i < std::size(b); ++i)
                sum = sum + static_cast<std::size_t>(std::data(b)[i]);
        });
    }

    // Accessors for the wrong type must throw or return something, never
    // read out of bounds.
    attempt([&] { (void)v.asInt64(); });
    attempt([&] { (void)v.asDouble(); });
    attempt([&] { (void)v.asStringView(); });
    attempt([&] { (void)v.asBool(); });
    attempt([&] { (void)v.arraySize(); });

    if (is_map) {
        // Recurse through exactly one path (mapEntries() where available),
        // otherwise nested maps cost 2^depth. The other path is still
        // exercised, without recursion.
        attempt([&] {
            std::size_t n = 0;
            for (std::string_view k : v.mapKeys()) {
                if (kStrictKeys<V> && !v.contains(k)) {
                    std::fprintf(stderr, "key not found via contains(): \"");
                    for (unsigned char ch : k) std::fprintf(stderr, "\\x%02x", ch);
                    std::fprintf(stderr, "\" (len %zu)\n", k.size());
                    FUZZ_CHECK(false, "mapKeys() key not contains()");
                }
                if (++n <= 32) (void)v[k].isNull();
            }
            (void)v.contains(std::string_view("\xff no such key"));
        });
        if constexpr (requires { v.mapEntries(); }) {
            attempt([&] {
                for (auto&& e : v.mapEntries()) {
                    (void)e.key.size();
                    walk(e.value, depth + 1);
                }
            });
        } else {
            attempt([&] {
                std::size_t n = 0;
                for (std::string_view k : v.mapKeys()) {
                    if (++n > 32) break;
                    walk(v[k], depth + 1);
                }
            });
        }
    }
    if (is_array) {
        attempt([&] {
            const std::size_t n = v.arraySize();
            // Spot-check indexing without recursing (see is_map above).
            if (n > 0) { (void)v[0].isNull(); (void)v[n - 1].isNull(); }
            try { (void)v[n].isNull(); } catch (const std::exception&) {}
            if constexpr (requires { v.elements(); }) {
                std::size_t count = 0;
                for (auto&& e : v.elements()) {
                    if (count < 1024) walk(e, depth + 1);
                    ++count;
                }
                FUZZ_CHECK(count == n, "elements() count != arraySize()");
            } else {
                const std::size_t lim = n < 1024 ? n : 1024;
                for (std::size_t i = 0; i < lim; ++i) walk(v[i], depth + 1);
            }
        });
    }
}

template<class P>
void fuzz_one(const std::uint8_t* data, std::size_t size) {
    using D = typename P::Deserializer;
    std::span<const std::uint8_t> bytes(data, size);

    try {
        D d(bytes);
        walk(d, 0);

        // translate() to JSON, and through MsgPack to JSON: the two must
        // agree, since MsgPack represents every Reader type losslessly.
        std::string direct, via_msgpack;
        bool direct_ok = false;
        try {
            auto j = zerialize::translate<zerialize::JSON>(d);
            direct = j.to_string(false);
            direct_ok = true;
        } catch (const std::exception&) {}
        if (direct_ok) {
            auto m = zerialize::translate<zerialize::MsgPack>(d);
            walk(m, 0);
            auto j2 = zerialize::translate<zerialize::JSON>(m);
            via_msgpack = j2.to_string(false);
            if (direct != via_msgpack) {
                std::fprintf(stderr, "direct:      %.300s\nvia msgpack: %.300s\n",
                             direct.c_str(), via_msgpack.c_str());
                FUZZ_CHECK(false, "translate<JSON> differs from translate<JSON>(translate<MsgPack>)");
            }
        }

        // Same-protocol translate: the raw-copy path where it exists. The
        // result must read back without error and say the same thing.
        try {
            auto same = zerialize::translate<P>(d);
            walk(same, 0);
            // Flex's writer sorts map keys, so a crafted map whose keys are
            // out of order round-trips reordered; skip the comparison there.
            if (direct_ok && kStrictKeys<D>) {
                auto j3 = zerialize::translate<zerialize::JSON>(same);
                if (j3.to_string(false) != direct) {
                    std::fprintf(stderr, "direct:     %.300s\nround trip: %.300s\n",
                                 direct.c_str(), j3.to_string(false).c_str());
                    FUZZ_CHECK(false, "translate<P> round trip changed the value");
                }
            }
        } catch (const std::exception&) {}

        // Columnar helpers: errors are expected for most shapes.
        try { (void)zerialize::expand_columnar<zerialize::JSON>(d); } catch (const std::exception&) {}
        try { (void)zerialize::collapse_columnar<zerialize::JSON>(d); } catch (const std::exception&) {}
        try {
            auto rows = zerialize::columnar_rows(d);
            std::size_t r = 0;
            for (auto&& row : rows) {
                if (++r > 64) break;
                walk(row, 0);
            }
        } catch (const std::exception&) {}
    } catch (const std::exception&) {
    }
}

} // namespace zfuzz
