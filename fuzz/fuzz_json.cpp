// libFuzzer target: zerialize's JSON reader. See fuzz_reader.hpp.
#include "fuzz_reader.hpp"
#include <zerialize/protocols/json.hpp>

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    zfuzz::fuzz_one<zerialize::JSON>(data, size);
    return 0;
}
