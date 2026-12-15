// libFuzzer target: zerialize's Flex reader. See fuzz_reader.hpp.
#include "fuzz_reader.hpp"
#include <zerialize/protocols/flex.hpp>

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    zfuzz::fuzz_one<zerialize::Flex>(data, size);
    return 0;
}
