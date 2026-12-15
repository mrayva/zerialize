// Triage helper: prints how a protocol's reader sees an input file - the
// type, size and keys of each value, a few levels deep - so a fuzzer
// artifact can be understood without a debugger.
// Usage: inspect <protocol> <file>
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
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

namespace z = zerialize;

template<class V>
void show(const V& v, int depth, const std::string& indent) {
    auto line = [&](const std::string& s) { std::printf("%s%s\n", indent.c_str(), s.c_str()); };
    try {
        if (v.isNull()) return line("null");
        if (v.isBool()) return line(std::string("bool ") + (v.asBool() ? "true" : "false"));
        if (v.isInt()) return line("int " + std::to_string(v.asInt64()));
        if (v.isUInt()) return line("uint " + std::to_string(v.asUInt64()));
        if (v.isFloat()) return line("float " + std::to_string(v.asDouble()));
        if (v.isString()) return line("string len=" + std::to_string(v.asStringView().size()));
        if (v.isBlob()) return line("blob len=" + std::to_string(std::size(v.asBlob())));
        if (v.isMap()) {
            std::size_t n = 0;
            for (auto k : v.mapKeys()) { (void)k; ++n; }
            line("map entries=" + std::to_string(n));
            if (depth >= 4) return;
            std::size_t i = 0;
            for (auto k : v.mapKeys()) {
                if (++i > 8) { line("  ..."); break; }
                std::printf("%s  key \"%.*s\" (len %zu):\n", indent.c_str(), int(k.size() > 40 ? 40 : k.size()), k.data(), k.size());
                show(v[k], depth + 1, indent + "    ");
            }
            return;
        }
        if (v.isArray()) {
            const std::size_t n = v.arraySize();
            line("array size=" + std::to_string(n));
            if (depth >= 4) return;
            for (std::size_t i = 0; i < n && i < 4; ++i) show(v[i], depth + 1, indent + "  ");
            if (n > 4) line("  ...");
            return;
        }
        line("(no type predicate matched)");
    } catch (const std::exception& e) {
        line(std::string("exception: ") + e.what());
    }
}

template<class P>
int run(const std::vector<std::uint8_t>& bytes) {
    try {
        typename P::Deserializer d(std::span<const std::uint8_t>(bytes.data(), bytes.size()));
        show(d, 0, "");
        // Also time the generic walk, which is what fuzzer timeouts hit.
        auto t0 = std::chrono::steady_clock::now();
        std::string outcome;
        try {
            auto j = z::translate<z::JSON>(d);
            outcome = "ok, " + std::to_string(j.to_string(false).size()) + " bytes of JSON";
        } catch (const std::exception& e) {
            outcome = std::string("threw: ") + e.what();
        }
        double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        std::printf("translate<JSON>: %s (%.1f ms)\n", outcome.c_str(), ms);
    } catch (const std::exception& e) {
        std::printf("constructor threw: %s\n", e.what());
    }
    return 0;
}

int main(int argc, char** argv) {
    if (argc != 3) { std::fprintf(stderr, "usage: inspect <protocol> <file>\n"); return 2; }
    std::ifstream f(argv[2], std::ios::binary);
    std::vector<std::uint8_t> bytes((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    std::string p = argv[1];
    if (p == "json") return run<z::JSON>(bytes);
    if (p == "msgpack") return run<z::MsgPack>(bytes);
    if (p == "cbor") return run<z::CBOR>(bytes);
    if (p == "bson") return run<z::Bson>(bytes);
    if (p == "flex") return run<z::Flex>(bytes);
    if (p == "zera") return run<z::Zera>(bytes);
    if (p == "ion") return run<z::Ion>(bytes);
    if (p == "beve") return run<z::Beve>(bytes);
    std::fprintf(stderr, "unknown protocol\n");
    return 2;
}
