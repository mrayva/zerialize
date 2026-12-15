// libFuzzer target: zerialize's CBOR reader. See fuzz_reader.hpp.
#include "fuzz_reader.hpp"
#include <zerialize/protocols/cbor.hpp>

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    zfuzz::fuzz_one<zerialize::CBOR>(data, size);
    return 0;
}
