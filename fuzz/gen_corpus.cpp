// Writes seed inputs for the fuzz targets: a handful of representative
// documents (scalars of every type, nesting, a columnar record, a blob),
// encoded in each protocol. Usage: gen_corpus <out-dir>
#include <zerialize/zerialize.hpp>
#include <zerialize/protocols/json.hpp>
#include <zerialize/protocols/msgpack.hpp>
#include <zerialize/protocols/cbor.hpp>
#include <zerialize/protocols/bson.hpp>
#include <zerialize/protocols/flex.hpp>
#include <zerialize/protocols/zera.hpp>
#include <zerialize/protocols/ion.hpp>
#include <zerialize/protocols/beve.hpp>

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <string>
#include <vector>

namespace z = zerialize;
using z::dyn::Value;

static std::vector<Value> seeds() {
    std::vector<Value> out;

    Value::Map all;
    all.emplace_back("neg", Value(static_cast<std::int64_t>(-12345)));
    all.emplace_back("min", Value(std::numeric_limits<std::int64_t>::min()));
    all.emplace_back("umax", Value(std::numeric_limits<std::uint64_t>::max()));
    all.emplace_back("small", Value(static_cast<std::int64_t>(7)));
    all.emplace_back("pi", Value(3.14159));
    all.emplace_back("t", Value(true));
    all.emplace_back("f", Value(false));
    all.emplace_back("nil", Value());
    all.emplace_back("s", Value(std::string("hello")));
    all.emplace_back("long", Value(std::string(300, 'x')));
    std::vector<std::byte> blob{std::byte{0xDE}, std::byte{0xAD}, std::byte{0xBE}, std::byte{0xEF}};
    all.emplace_back("blob", Value::blob(blob));
    Value::Array arr;
    arr.push_back(Value(static_cast<std::int64_t>(1)));
    arr.push_back(Value(std::string("two")));
    arr.push_back(Value(3.0));
    Value::Map inner;
    inner.emplace_back("k", Value(static_cast<std::int64_t>(9)));
    arr.push_back(Value::map(std::move(inner)));
    all.emplace_back("arr", Value::array(std::move(arr)));
    out.push_back(Value::map(std::move(all)));

    // Columnar record: equal-length arrays, the shape columnar_rows() reads.
    Value::Map col;
    Value::Array ids, names, scores;
    for (int i = 0; i < 4; ++i) {
        ids.push_back(Value(static_cast<std::int64_t>(i)));
        names.push_back(Value(std::string("n") + std::to_string(i)));
        scores.push_back(Value(i * 1.5));
    }
    col.emplace_back("id", Value::array(std::move(ids)));
    col.emplace_back("name", Value::array(std::move(names)));
    col.emplace_back("score", Value::array(std::move(scores)));
    out.push_back(Value::map(std::move(col)));

    // Array of row objects, the shape collapse_columnar() reads.
    Value::Array rows;
    for (int i = 0; i < 3; ++i) {
        Value::Map r;
        r.emplace_back("id", Value(static_cast<std::int64_t>(i)));
        r.emplace_back("v", Value(std::string("x")));
        rows.push_back(Value::map(std::move(r)));
    }
    out.push_back(Value::array(std::move(rows)));

    // Homogeneous numeric arrays (BEVE encodes these as typed arrays).
    Value::Map typed;
    Value::Array ints, dbls;
    for (int i = 0; i < 8; ++i) {
        ints.push_back(Value(static_cast<std::int64_t>(i * 1000)));
        dbls.push_back(Value(i * 0.25));
    }
    typed.emplace_back("ints", Value::array(std::move(ints)));
    typed.emplace_back("dbls", Value::array(std::move(dbls)));
    out.push_back(Value::map(std::move(typed)));

    out.push_back(Value(static_cast<std::int64_t>(42)));
    out.push_back(Value(std::string("scalar")));
    out.push_back(Value::map({}));
    out.push_back(Value::array({}));
    return out;
}

template<class P>
static void emit(const std::filesystem::path& root, const char* dir) {
    auto d = root / dir;
    std::filesystem::create_directories(d);
    int i = 0;
    for (auto& v : seeds()) {
        try {
            z::ZBuffer b = z::serialize<P>(v);
            std::ofstream(d / ("seed" + std::to_string(i)), std::ios::binary)
                .write(reinterpret_cast<const char*>(b.data()), static_cast<std::streamsize>(b.size()));
        } catch (const std::exception& e) {
            std::cerr << dir << " seed" << i << ": " << e.what() << "\n";
        }
        ++i;
    }
}

int main(int argc, char** argv) {
    if (argc != 2) { std::cerr << "usage: gen_corpus <out-dir>\n"; return 2; }
    std::filesystem::path root(argv[1]);
    emit<z::JSON>(root, "json");
    emit<z::MsgPack>(root, "msgpack");
    emit<z::CBOR>(root, "cbor");
    emit<z::Bson>(root, "bson");
    emit<z::Flex>(root, "flex");
    emit<z::Zera>(root, "zera");
    emit<z::Ion>(root, "ion");
    emit<z::Beve>(root, "beve");
    return 0;
}
