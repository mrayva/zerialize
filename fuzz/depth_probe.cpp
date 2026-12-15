// Nesting-depth probe: builds [[[...null...]]] nested N deep with each
// protocol's own writer, then decodes it and translates it to JSON and
// MsgPack. Usage: depth_probe <protocol> <depth>
// Exit 0 = handled (decoded or rejected with an exception); a crash means
// unbounded recursion on attacker-controlled nesting.
#include <zerialize/zerialize.hpp>
#include <zerialize/protocols/json.hpp>
#include <zerialize/protocols/msgpack.hpp>
#include <zerialize/protocols/cbor.hpp>
#include <zerialize/protocols/bson.hpp>
#include <zerialize/protocols/flex.hpp>
#include <zerialize/protocols/zera.hpp>
#include <zerialize/protocols/ion.hpp>
#include <zerialize/protocols/beve.hpp>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace z = zerialize;

template<class P>
int probe(std::size_t depth) {
    std::vector<std::uint8_t> bytes;
    try {
        typename P::RootSerializer rs;
        typename P::Serializer w(rs);
        for (std::size_t i = 0; i < depth; ++i) w.begin_array(1);
        w.null();
        for (std::size_t i = 0; i < depth; ++i) w.end_array();
        z::ZBuffer b = rs.finish();
        bytes.assign(b.data(), b.data() + b.size());
    } catch (const std::exception& e) {
        std::printf("%s depth %zu: writer refused: %s\n", P::Name, depth, e.what());
        return 0;
    }
    auto t0 = std::chrono::steady_clock::now();
    std::string outcome = "ok";
    try {
        typename P::Deserializer d(std::span<const std::uint8_t>(bytes.data(), bytes.size()));
        auto j = z::translate<z::JSON>(d);
        auto m = z::translate<z::MsgPack>(d);
        (void)j; (void)m;
    } catch (const std::exception& e) {
        outcome = std::string("rejected: ") + e.what();
    }
    double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    std::printf("%s depth %zu (%zu bytes): %s in %.1f ms\n", P::Name, depth, bytes.size(), outcome.c_str(), ms);
    return 0;
}

int main(int argc, char** argv) {
    if (argc != 3) { std::fprintf(stderr, "usage: depth_probe <protocol> <depth>\n"); return 2; }
    std::string p = argv[1];
    std::size_t depth = std::strtoull(argv[2], nullptr, 10);
    if (p == "json") return probe<z::JSON>(depth);
    if (p == "msgpack") return probe<z::MsgPack>(depth);
    if (p == "cbor") return probe<z::CBOR>(depth);
    if (p == "bson") return probe<z::Bson>(depth);
    if (p == "flex") return probe<z::Flex>(depth);
    if (p == "zera") return probe<z::Zera>(depth);
    if (p == "ion") return probe<z::Ion>(depth);
    if (p == "beve") return probe<z::Beve>(depth);
    std::fprintf(stderr, "unknown protocol\n");
    return 2;
}
