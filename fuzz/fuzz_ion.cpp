// libFuzzer target: zerialize's Ion reader. See fuzz_reader.hpp.
#include "fuzz_reader.hpp"
#include <zerialize/protocols/ion.hpp>

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    zfuzz::fuzz_one<zerialize::Ion>(data, size);
    return 0;
}
