// libFuzzer target: zerialize's MsgPack reader. See fuzz_reader.hpp.
#include "fuzz_reader.hpp"
#include <zerialize/protocols/msgpack.hpp>

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    zfuzz::fuzz_one<zerialize::MsgPack>(data, size);
    return 0;
}
