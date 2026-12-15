#pragma once
//
// Regression tests for malformed or hostile input. Each case is a minimal
// hand-built input for a bug found by fuzzing (see ../fuzz) or review; a
// regression shows up as a crash, a hang, or an exception where a value
// should have been read (or the reverse).
//
#include <zerialize/zerialize.hpp>

#include <cstdint>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace untrusted_tests {

using namespace zerialize;
using Bytes = std::vector<std::uint8_t>;

template<class F>
void expect_throws(const char* what, F&& f) {
    try {
        f();
    } catch (const std::exception&) {
        std::cout << "  ok: " << what << "\n";
        return;
    }
    throw std::runtime_error(std::string("expected an exception: ") + what);
}

inline void expect(bool cond, const char* what) {
    if (!cond) throw std::runtime_error(std::string("check failed: ") + what);
    std::cout << "  ok: " << what << "\n";
}

// [[[...null...]]] nested `depth` deep, built with P's own writer.
template<class P>
Bytes nested_arrays(std::size_t depth) {
    typename P::RootSerializer rs;
    typename P::Serializer w(rs);
    for (std::size_t i = 0; i < depth; ++i) w.begin_array(1);
    w.null();
    for (std::size_t i = 0; i < depth; ++i) w.end_array();
    ZBuffer b = rs.finish();
    return Bytes(b.data(), b.data() + b.size());
}

template<class P>
void test_nesting_limit() {
    // Within the limit: reads and translates normally.
    {
        Bytes ok = nested_arrays<P>(kMaxDepth / 2);
        typename P::Deserializer d(ok);
        auto j = translate<JSON>(d);
        (void)j;
    }
    // Past it: rejected with an exception, not a stack overflow.
    Bytes deep = nested_arrays<P>(kMaxDepth + 10);
    expect_throws((std::string(P::Name) + ": nesting past ZERIALIZE_MAX_DEPTH is rejected").c_str(), [&] {
        typename P::Deserializer d(deep);
        auto j = translate<JSON>(d);
        (void)j;
    });
}

#ifdef ZERIALIZE_HAS_JSON
inline void test_json_ranges() {
    JSON::Deserializer d(std::string_view(R"({"big":300,"neg":-1,"huge":18446744073709551615})"));
    expect_throws("json: 300 read as int8 is out of range (used to give 44)", [&] { (void)d["big"].asInt8(); });
    expect_throws("json: -1 read as uint32 is rejected", [&] { (void)d["neg"].asUInt32(); });
    expect_throws("json: 2^64-1 read as int64 is out of range (used to give -1)", [&] { (void)d["huge"].asInt64(); });
    expect(d["big"].asInt16() == 300 && d["huge"].asUInt64() == 18446744073709551615ull,
           "json: in-range values still read");
}
#endif

#ifdef ZERIALIZE_HAS_MSGPACK
inline void test_msgpack_untrusted() {
    // Raw-copy path: only the root value's own bytes are copied.
    {
        Bytes in{0x01, 0xc1, 0xc1};   // fixint 1, then trailing bytes
        MsgPack::Deserializer d(in);
        auto out = translate<MsgPack>(d);
        expect(out.raw_view().size() == 1 && out.raw_view()[0] == 0x01,
               "msgpack: raw copy drops trailing bytes after the root value");
    }
    expect_throws("msgpack: raw copy of a truncated root is rejected", [] {
        Bytes in{0x92, 0x01};         // array of 2 with one element
        MsgPack::Deserializer d(in);
        (void)translate<MsgPack>(d);
    });
    expect_throws("msgpack: raw copy of empty input is rejected", [] {
        Bytes in;
        MsgPack::Deserializer d(in);
        (void)translate<MsgPack>(d);
    });
    // Map size comes from the header, and iteration still validates.
    {
        Bytes in{0x82, 0xa1, 'a', 0x01, 0xa1, 'b', 0x02};
        MsgPack::Deserializer d(in);
        expect(d.mapSize() == 2, "msgpack: mapSize() reads the header count");
        std::size_t n = 0;
        for (auto&& e : d.mapEntries()) { (void)e; ++n; }
        expect(n == 2, "msgpack: mapEntries() visits every entry");
    }
    expect_throws("msgpack: iterating a map that claims more entries than it has throws", [] {
        Bytes in{0x83, 0xa1, 'a', 0x01};
        MsgPack::Deserializer d(in);
        for (auto&& e : d.mapEntries()) (void)e.value.asInt64();
    });
}
#endif

#ifdef ZERIALIZE_HAS_CBOR
inline void test_cbor_untrusted() {
    // Indefinite-length containers used to never finish iterating: the
    // iterator stopped on the 0xFF break byte, one short of end().
    {
        Bytes in{0x9f, 0xff};                       // [_ ]
        CBOR::Deserializer d(in);
        std::size_t n = 0;
        for (auto&& e : d.elements()) { (void)e; ++n; }
        expect(n == 0 && d.arraySize() == 0, "cbor: empty indefinite array iterates to the end");
        expect(translate<JSON>(d).to_string(false) == "[]", "cbor: empty indefinite array translates");
    }
    {
        Bytes in{0x9f, 0x01, 0x02, 0xff};           // [_ 1, 2]
        CBOR::Deserializer d(in);
        std::size_t n = 0;
        for (auto&& e : d.elements()) { (void)e; ++n; }
        expect(n == 2 && d.arraySize() == 2 && d[1].asInt64() == 2, "cbor: indefinite array elements");
        expect(translate<JSON>(d).to_string(false) == "[1,2]", "cbor: indefinite array translates");
    }
    {
        Bytes in{0xbf, 0x61, 'a', 0x01, 0x61, 'b', 0x02, 0xff};   // {_ "a": 1, "b": 2}
        CBOR::Deserializer d(in);
        std::size_t keys = 0, entries = 0;
        for (auto k : d.mapKeys()) { (void)k; ++keys; }
        for (auto&& e : d.mapEntries()) { (void)e; ++entries; }
        expect(keys == 2 && entries == 2 && d["b"].asInt64() == 2 && d.contains("a"),
               "cbor: indefinite map iterates and looks up");
    }
    // A 64-bit length near 2^64 used to wrap the bounds check and hand out
    // a string_view far past the end of the buffer.
    expect_throws("cbor: text string with length 2^64-1 is rejected", [] {
        Bytes in{0x7b, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff};
        CBOR::Deserializer d(in);
        (void)d.asStringView();
    });
    expect_throws("cbor: map key with length 2^64-1 is rejected", [] {
        Bytes in{0xa1, 0x7b, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0x01};
        CBOR::Deserializer d(in);
        for (auto k : d.mapKeys()) (void)k;
    });
    expect_throws("cbor: indefinite string chunk with length 2^64-1 is rejected", [] {
        Bytes in{0x7f, 0x7b, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff};
        CBOR::Deserializer d(in);
        (void)d.asString();
    });
    // Tags chain one byte per level.
    expect_throws("cbor: a long chain of tags is rejected", [] {
        Bytes in{0x82};
        in.insert(in.end(), kMaxDepth + 10, 0xc6);
        in.push_back(0x01);
        in.push_back(0x02);
        CBOR::Deserializer d(in);
        for (auto&& e : d.elements()) (void)e;
    });
    expect_throws("cbor: a stray break byte is rejected", [] {
        Bytes in{0x82, 0xff, 0x01};
        CBOR::Deserializer d(in);
        for (auto&& e : d.elements()) (void)e;
    });
}
#endif

#ifdef ZERIALIZE_HAS_BSON
inline void test_bson_untrusted() {
    // Outer document of 13 bytes whose only element is a sub-document that
    // claims 9 bytes, running past the outer terminator into trailing bytes
    // that look like another element. Before the fix the key iterators
    // walked out of the outer document and reported that key.
    const Bytes in{
        13, 0, 0, 0,             // outer length 13
        0x03, 'a', 0x00,         // element: document "a"
        9, 0, 0, 0,              // inner length 9 (runs past the outer document)
        0x00,                    // ...
        0x00,                    // outer terminator (offset 12)
        0x0a, 'x', 0x00, 0x00,   // bytes past the outer document
    };
    expect_throws("bson: element running past its document's end is rejected (mapKeys)", [&] {
        Bson::Deserializer d(in);
        for (auto k : d.mapKeys()) (void)k;
    });
    expect_throws("bson: element running past its document's end is rejected (mapEntries)", [&] {
        Bson::Deserializer d(in);
        for (auto&& e : d.mapEntries()) (void)e;
    });
    expect_throws("bson: document without its 0x00 terminator is rejected", [] {
        Bytes bad{5, 0, 0, 0, 0x01};
        Bson::Deserializer d(bad);
        for (auto k : d.mapKeys()) (void)k;
    });
}
#endif

#ifdef ZERIALIZE_HAS_FLEXBUFFERS
inline void test_flex_untrusted() {
    expect_throws("flex: buffer with arbitrary offsets fails verification", [] {
        Bytes in{0x10, 0x20, 0x30, 0x40, 0xff, 0x7f, 0x2c, 0x04};
        Flex::Deserializer d(in);
        (void)d.isMap();
    });
    {
        auto b = serialize<Flex>(zmap<"a", "b">(1, "two"));
        Flex::Deserializer d(b.buf());
        expect(d["a"].asInt64() == 1 && d["b"].asString() == "two",
               "flex: a valid buffer still reads after verification");
    }
}
#endif

#ifdef ZERIALIZE_HAS_ZERA
inline void test_zera_untrusted() {
    auto u32_at = [](const Bytes& b, std::size_t at) {
        return std::uint32_t(b[at]) | (std::uint32_t(b[at + 1]) << 8) |
               (std::uint32_t(b[at + 2]) << 16) | (std::uint32_t(b[at + 3]) << 24);
    };
    auto put_u32 = [](Bytes& b, std::size_t at, std::uint32_t v) {
        for (int i = 0; i < 4; ++i) b[at + i] = std::uint8_t(v >> (8 * i));
    };
    constexpr std::size_t env = zera::HeaderSize;

    // [[null]] with the inner array's ValueRef pointed back at the outer
    // array's payload: a cycle.
    {
        auto z = serialize<Zera>(zvec(zvec(nullptr)));
        Bytes b(z.data(), z.data() + z.size());
        const std::uint32_t root_ofs = u32_at(b, 8);
        const std::uint32_t outer = u32_at(b, env + root_ofs + 4);   // root VR's a()
        put_u32(b, env + outer + 4 + 4, outer);                       // element VR's a()
        expect_throws("zera: a container that contains itself is rejected", [&] {
            Zera::Deserializer d(b);
            (void)translate<JSON>(d);
        });
    }
    // A map whose entry count runs past the envelope.
    {
        auto z = serialize<Zera>(zmap<"k">(1));
        Bytes b(z.data(), z.data() + z.size());
        const std::uint32_t root_ofs = u32_at(b, 8);
        const std::uint32_t obj = u32_at(b, env + root_ofs + 4);
        put_u32(b, env + obj, 1000);
        expect_throws("zera: map entry count past the envelope is rejected", [&] {
            Zera::Deserializer d(b);
            for (auto k : d.mapKeys()) (void)k;
        });
    }
}
#endif

#ifdef ZERIALIZE_HAS_ION
inline void test_ion_untrusted() {
    const Bytes bvm{0xe0, 0x01, 0x00, 0xea};
    // String whose VarUInt length is 2^63-1: the bounds check used to wrap.
    expect_throws("ion: string with a length near 2^63 is rejected", [&] {
        Bytes in = bvm;
        in.insert(in.end(), {0x8e, 0x7f, 0x7f, 0x7f, 0x7f, 0x7f, 0x7f, 0x7f, 0x7f, 0xff});
        Ion::Deserializer d(in);
        (void)d.asStringView();
    });
    expect_throws("ion: VarUInt wider than 64 bits is rejected", [&] {
        Bytes in = bvm;
        in.insert(in.end(), {0x8e, 0x7f, 0x7f, 0x7f, 0x7f, 0x7f, 0x7f, 0x7f, 0x7f, 0x7f, 0xff});
        Ion::Deserializer d(in);
        (void)d.isString();
    });
    // List of length 2 whose element claims 4 bytes of content: before the
    // fix, iteration stepped past the list's end and never stopped.
    const Bytes overshoot = [&] {
        Bytes in = bvm;
        in.insert(in.end(), {0xb2, 0x84, 'a', 'b', 'c', 'd'});
        return in;
    }();
    expect_throws("ion: list element running past the list's end is rejected (arraySize)", [&] {
        Ion::Deserializer d(overshoot);
        (void)d.arraySize();
    });
    expect_throws("ion: list element running past the list's end is rejected (elements)", [&] {
        Ion::Deserializer d(overshoot);
        for (auto&& e : d.elements()) (void)e;
    });
    // Annotation wrapper whose annotations fill the whole wrapper, at the
    // very end of the buffer: no wrapped value to read.
    expect_throws("ion: annotation wrapper with no wrapped value is rejected", [&] {
        Bytes in = bvm;
        in.insert(in.end(), {0xe2, 0x81, 0x83});
        Ion::Deserializer d(in);
        (void)d.isNull();
    });
}
#endif

#ifdef ZERIALIZE_HAS_BEVE
inline void test_beve_untrusted() {
    // BEVE headers used below: 0x05 generic array; 0x3c typed array of
    // strings; 0x14 typed array of uint8. A count is a compressed integer:
    // one byte holding n << 2, or two bytes (little-endian) holding
    // (n << 2) | 1.

    // Generic array claiming 1000 null elements but holding 2. glaze's
    // iterator stopped at the end of the data, so translate<JSON> wrote 2
    // elements while translate<MsgPack> wrote a header saying 1000.
    const Bytes generic_short{0x05, 0xa1, 0x0f, 0x00, 0x00};
    expect_throws("beve: generic array count larger than its data is rejected (arraySize)", [&] {
        Beve::Deserializer d(generic_short);
        (void)d.arraySize();
    });
    expect_throws("beve: generic array count larger than its data is rejected (translate)", [&] {
        Beve::Deserializer d(generic_short);
        (void)translate<MsgPack>(d);
    });

    // Typed string array claiming 3 elements, with the second one cut off.
    // glaze's operator[](i) rescanned from the start for every element and
    // read a cut-off length as 0 without advancing, so a large enough
    // count looped for minutes on a 100-byte input.
    expect_throws("beve: truncated typed string array is rejected", [] {
        Beve::Deserializer d(Bytes{0x3c, 0x0c, 0x08, 'a', 'b', 0x01});
        for (auto&& e : d.elements()) (void)e.asStringView();
    });
    expect_throws("beve: typed string array count larger than its data is rejected", [] {
        Beve::Deserializer d(Bytes{0x3c, 0x91, 0x01, 0x08, 'a', 'b'});
        (void)d.arraySize();
    });
    expect_throws("beve: typed uint8 array count larger than its data is rejected", [] {
        Beve::Deserializer d(Bytes{0x14, 0x28, 0x01, 0x02});
        (void)d.arraySize();
    });

    // {"n": {"x": 1.5, "y": null}, "id": 7, "name": "héllo", "tags": ["a", "b"]}
    // as BEVE (51 bytes). Truncated copies used to decode with no error:
    // cut at 21 bytes it read as a 1-entry map (glaze's iterator stops at
    // the end of the buffer), cut at 49 the last string read as "".
    const Bytes full{0x03, 0x10, 0x04, 0x6e, 0x03, 0x08, 0x04, 0x78, 0x61, 0x00, 0x00, 0x00, 0x00, 0x00,
                     0x00, 0xf8, 0x3f, 0x04, 0x79, 0x00, 0x08, 0x69, 0x64, 0x09, 0x07, 0x10, 0x6e, 0x61,
                     0x6d, 0x65, 0x02, 0x18, 0x68, 0xc3, 0xa9, 0x6c, 0x6c, 0x6f, 0x10, 0x74, 0x61, 0x67,
                     0x73, 0x05, 0x08, 0x02, 0x04, 0x61, 0x02, 0x04, 0x62};
    expect(translate<JSON>(Beve::Deserializer(full)).to_string(false) ==
               R"({"n":{"x":1.5,"y":null},"id":7,"name":"héllo","tags":["a","b"]})",
           "beve: the untruncated document reads in full");
    for (std::size_t cut : {std::size_t(21), std::size_t(29), std::size_t(42), std::size_t(49)}) {
        const Bytes part(full.begin(), full.begin() + cut);
        expect_throws(("beve: document truncated to " + std::to_string(cut) + " bytes is rejected").c_str(), [&] {
            (void)translate<JSON>(Beve::Deserializer(part));
        });
    }
    expect_throws("beve: map count larger than its data is rejected", [] {
        Beve::Deserializer d(Bytes{0x03, 0xa1, 0x0f, 0x04, 0x61, 0x00});
        for (auto k : d.mapKeys()) (void)k;
    });
    expect_throws("beve: string whose bytes are cut off is rejected", [] {
        Beve::Deserializer d(Bytes{0x02, 0x10, 'a', 'b'});
        (void)d.asStringView();
    });

    // A well-formed typed string array still reads, both ways.
    {
        Beve::Deserializer d(Bytes{0x3c, 0x08, 0x04, 'a', 0x08, 'b', 'c'});
        std::string joined;
        for (auto&& e : d.elements()) joined += std::string(e.asStringView()) + ",";
        expect(d.arraySize() == 2 && joined == "a,bc," && d[1].asString() == "bc",
               "beve: typed string array reads by iteration and by index");
    }
}
#endif

inline void run_all() {
    std::cout << "== Untrusted-input regression tests ==\n";
#ifdef ZERIALIZE_HAS_JSON
    test_nesting_limit<JSON>();
    test_json_ranges();
#endif
#ifdef ZERIALIZE_HAS_MSGPACK
    test_nesting_limit<MsgPack>();
    test_msgpack_untrusted();
#endif
#ifdef ZERIALIZE_HAS_CBOR
    test_nesting_limit<CBOR>();
    test_cbor_untrusted();
#endif
#ifdef ZERIALIZE_HAS_BSON
    test_nesting_limit<Bson>();
    test_bson_untrusted();
#endif
#ifdef ZERIALIZE_HAS_FLEXBUFFERS
    test_nesting_limit<Flex>();
    test_flex_untrusted();
#endif
#ifdef ZERIALIZE_HAS_ZERA
    test_nesting_limit<Zera>();
    test_zera_untrusted();
#endif
#ifdef ZERIALIZE_HAS_ION
    test_nesting_limit<Ion>();
    test_ion_untrusted();
#endif
#ifdef ZERIALIZE_HAS_BEVE
    test_nesting_limit<Beve>();
    test_beve_untrusted();
#endif
    std::cout << "== Untrusted-input regression tests passed ==\n\n";
}

} // namespace untrusted_tests
