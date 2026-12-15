# Changelog

All notable changes to this project are documented in this file.

The format is based on [Keep a Changelog](https://keepachangelog.com/en/1.1.0/).

## [Unreleased]

An audit of every reader against untrusted input: libFuzzer harnesses for all
eight protocols plus review. Several readers could crash, hang or read out of
bounds on malformed bytes; consumers that decode network input (anything
calling `columnar_rows()`, `translate()` or the accessors on received data)
should upgrade.

### Security

- **Nesting limit.** Every reader, `translate()`/`write_value()` and the CBOR
  debug dump now stop at `ZERIALIZE_MAX_DEPTH` nesting levels (default 128,
  new [`limits.hpp`](include/zerialize/limits.hpp)) and throw
  `DeserializationError`. Before, ~100k levels of `[` overflowed the stack in
  JSON, MsgPack, Flex, Zera, Ion and BEVE, and MsgPack skipping was quadratic
  in depth.
- **MsgPack:** `raw_view()`/raw copy of a truncated root read past the input.
- **CBOR:** lengths near 2^64 wrapped the bounds checks; reserved
  additional-info values, indefinite-length scalars, stray break bytes and
  long tag chains were accepted. All container walks now share one bounded
  cursor.
- **BSON:** an element's declared size could run past its enclosing
  document; documents without their `0x00` terminator were accepted.
- **Flex:** buffers are now checked with the flatbuffers `Verifier` (depth
  limit `ZERIALIZE_MAX_DEPTH`) before use; arbitrary offsets used to read
  out of bounds. This costs ~60% extra on Flex decode; Flex has no cheaper
  safe path.
- **Zera:** the ValueRef graph is validated once on construction (bounds,
  cycles, counts, with a reachable-node budget of `envelope_size / 16`);
  containers that contain themselves used to recurse forever. ~15–20% extra
  decode cost.
- **Ion:** VarUInt shifts overflowed past 64 bits; lengths near 2^63 wrapped
  the bounds check; list/struct elements and annotation wrappers could
  overrun their container.
- **BEVE:** typed string arrays are decoded by zerialize with checked
  lengths (glaze's lazy indexing looped for minutes on a truncated array and
  rescanned from the start for each element); array counts larger than the
  remaining data are rejected, so `arraySize()` and `elements()` always
  agree; iteration checks each element is inside the buffer. Truncated
  documents are now errors: maps yield exactly their declared entry count
  (a cut-off map used to read as a shorter map), and a string whose bytes
  are cut off throws instead of reading as `""`.
- **`write_value`** throws if a container yields a different number of
  children than its declared count, rather than emitting a count-first
  encoding whose header contradicts its body.

### Fixed

- **JSON:** `asInt64()` returned negative numbers for unsigned values above
  `INT64_MAX`; the narrow accessors (`asInt8/16/32`, `asUInt8/16/32`)
  truncated silently. They now throw on out-of-range values.

### Performance

- **MsgPack:** iterator `end()` is O(1), and `write_value` reads map counts
  from the header (new `mapSize()`): ~25% faster `columnar_rows()` walks.
- **CBOR:** ~10–20% faster walks from the shared cursor.
- Map keys are passed to writers as `string_view`; CBOR and BSON writers
  no longer copy blobs.

### Added

- [`fuzz/`](fuzz/): libFuzzer + ASan/UBSan targets for each protocol, a seed
  corpus generator, a nesting-depth probe and an `inspect` tool for triaging
  artifacts. Regression tests for every bug above are in
  [`test/test_untrusted_input.hpp`](test/test_untrusted_input.hpp).

### Known limitations

- Flex looks map keys up by binary search, so a crafted map with unsorted
  keys lists keys in `mapKeys()` that `contains()`/`operator[]` can't find;
  BEVE (glaze's lazy reader) has a similar case. Neither reads out of
  bounds.

### Changed

- Updated the vendored dependency pins: glaze `v8.0.0` → `v9.1.0`,
  jsoncons `v1.4.0` → `v1.10.0`, flatbuffers `v25.12.19` → `v26.12.11`,
  yyjson `0.12.0` → `0.13.0`, msgpack-c `c-7.0.1` → `c-7.0.2`,
  xtl `0.8.0` → `0.8.2`, xsimd `13.2.0` → `14.3.0`,
  xtensor `0.27.0` → `0.27.2`, Eigen `3.4.0` → `5.0.1` (fallback download,
  used only when no `Eigen3` package is found). No source changes were
  needed; the test suite passes with and without BEVE.

## [1.2.0] - 2026-08-13

A third protocol backend, hand-rolled from scratch against the wire format —
no runtime dependency on `ion-c` or `ion-rust`.

### Added

- **Ion binary** (`zerialize::Ion`, [`protocols/ion.hpp`](include/zerialize/protocols/ion.hpp)):
  both the reader and writer are hand-rolled. `ion-c`'s reader is a single
  stateful forward-only cursor with no zero-copy view type, which rules it
  out for a `Deserializer` whose `operator[]` must be `const` and safe to
  call multiple times in one expression (ordinary generic code relies on
  this; C++ doesn't guarantee argument evaluation order). The architecture
  used instead — a small, copyable value handle plus a `shared_ptr`-shared,
  once-resolved symbol table context — mirrors `ion-rust`'s `lazy` module
  (`LazyValue`/`LazyStruct`, `Copy`, "immutable; fields can be read any
  number of times") and reuses the same lifetime pattern `beve.hpp` already
  uses for the same reason (a raw pointer back to a document that could
  move on copy is exactly the class of bug that produced a real
  heap-buffer-overflow in glaze's own lazy reader). Every wire-format
  detail (VarUInt's continuation-bit convention — the opposite of
  protobuf/LEB128's; big-endian magnitude/float encoding — the opposite of
  BEVE's little-endian; the exact local symbol table struct shape) was
  verified against real bytes produced by `ion-c`'s own writer, and the
  reader was additionally cross-validated by parsing that real `ion-c`
  output independently of our own writer. Unlike BSON, Ion values are
  self-describing at the root, so there's no root document/array ambiguity
  and no bespoke test carve-out is needed. Enabled via `ZERIALIZE_ENABLE_ION`
  (default **on** — no new dependency, no C++ standard change). See
  [`protocols/Ion.md`](include/zerialize/protocols/Ion.md) for the wire
  format, symbol table design, and known v1 limitations (decimal/timestamp/
  clob are skippable but not yet exposed as scalars; shared/imported symbol
  tables are rejected with a clear error rather than silently misread).

## [1.1.0] - 2026-08-13

Two new protocol backends.

### Added

- **BEVE** (`zerialize::Beve`, [`protocols/beve.hpp`](include/zerialize/protocols/beve.hpp)):
  the `Deserializer` adapts [glaze](https://github.com/stephenberry/glaze)'s
  `lazy_beve_document`/`lazy_beve_view` for zero-copy, bounds-checked reading;
  the `Serializer` is a hand-rolled writer with no runtime dependency on
  glaze (glaze's own write path can't produce BEVE's typed-array encoding
  from a dynamic value tree, which would silently break blob
  round-tripping). Opt-in via `ZERIALIZE_ENABLE_BEVE` (default **off**),
  since glaze's own `CMakeLists.txt` hard-requires C++23, unlike every
  other protocol here, which build under this project's normal C++20
  baseline. See [`protocols/BEVE.md`](include/zerialize/protocols/BEVE.md).
- **BSON** (`zerialize::Bson`, [`protocols/bson.hpp`](include/zerialize/protocols/bson.hpp)):
  the `Serializer` wraps `jsoncons::bson::bson_bytes_encoder` (already a
  dependency, for CBOR); the `Deserializer` is hand-rolled and independent
  of jsoncons, matching the precedent `cbor.hpp` already set. Enabled via
  `ZERIALIZE_ENABLE_BSON` (default **on** — no new dependency, no C++
  standard change). Documents BSON's two format-inherent constraints (no
  top-level scalar; no unsigned 64-bit wire type) in
  [`protocols/BSON.md`](include/zerialize/protocols/BSON.md).

### Security

- **BEVE**: found and fixed a heap-buffer-overflow reachable from untrusted
  input in the underlying library: glaze v8.0.0's lazy
  `operator[](size_t)` on generic arrays doesn't verify the returned
  element pointer is within the buffer when the declared element count
  exceeds what's actually present. `BeveDeserializer` now bounds-checks
  every indexing/lookup result itself before trusting it (confirmed fixed
  under AddressSanitizer).

## [1.0.1] - 2026-08-02

A security/correctness hardening pass across every protocol backend, found and
verified with AddressSanitizer/UndefinedBehaviorSanitizer, plus a build
reliability fix and dependency pinning.

### Security

- **CBOR**: fixed three heap-buffer-overflow reads reachable from
  malformed/truncated input:
  - `asDouble()`/`asFloat()` read the float16/32/64 payload with no bounds
    check.
  - `contains()`'s map-key fast path built a `string_view` from unchecked
    header info instead of the bounds-checked `asString()`.
  - `KeysView` (`mapKeys()`) carried its own private copy of the
    header-parsing logic that omitted nearly all of the bounds checks the
    canonical implementation has.
- **MessagePack**: fixed the same class of bug, more pervasively — the
  `str_info()`, `bin_info()`, `arr_info()`, and `map_info()` header-parsing
  helpers read multi-byte length prefixes with no bounds checking at all, and
  `mp_skip()` validated headers but not payload lengths for string/binary
  markers, letting truncated input produce an out-of-range offset passed to
  `std::span::subspan()` (undefined behavior, not a safe throw).
- **FlexBuffers**: fixed an out-of-bounds read in `string()`/`key()` — both
  passed `std::string_view::data()/size()` straight to flatbuffers APIs that
  read one byte past the end expecting a trailing NUL (a guarantee
  `std::string_view`, unlike `std::string`, doesn't provide).
- **Tensor deserialization (Eigen)**: added an overflow check to
  `asEigenMatrixView()`'s `rows * cols * sizeof(T)` byte-size validation. A
  crafted tensor shape could previously wrap the check on 64-bit `size_t` and
  pass validation with a mismatched buffer, causing an uncontrolled
  allocation / crash instead of a clean `DeserializationError`.

### Fixed

- `zera::RootSerializer::finish()` and four related call sites (`zera`'s
  `contains()`/`operator[]`, and several tensor-deserialization `memcpy`s in
  `eigen.hpp`/`xtensor.hpp`) called `memcpy`/`memcmp` with a possibly-null
  source pointer from an empty container (e.g. a zero-element tensor, a
  0-row/0-column matrix, or an empty-string map key) — technically undefined
  behavior even for a zero-length copy. Guarded all of them, matching the
  convention already used elsewhere in these files.
- `fixed_string::c_str()` failed to compile whenever instantiated (called
  `.data()` on a raw `char[N]` array instead of returning it directly).
- `MsgPackRootSerializer` had no copy/move control despite owning a raw
  `msgpack_sbuffer` pointer, risking a double-free if ever copied; added
  explicit copy-deletion and a correct move that re-anchors the internal
  packer state.
- `json::RootSerializer` leaked its `yyjson_mut_doc*` if a `Writer` call (or
  the source `Reader` being translated from, via `translate<JSON>()`) threw
  before `finish()` was reached — happened on every failed deserialization
  translated to JSON, not just contrived cases.
- Fixed a header-only flatbuffers build failure that only manifested on a
  genuinely fresh build (`undefined reference to
  flatbuffers::ClassicLocale::instance_`) — flatbuffers' locale-handling code
  needs a translation unit this project never compiles; forced
  `FLATBUFFERS_LOCALE_INDEPENDENT=0` so the affected headers fall back to
  plain `strtod`/`strtoll` instead.
- `zbuffer.hpp` was missing `#include <memory>` (`ManagedPtr` uses
  `std::unique_ptr`), only surfacing when building this repo standalone.

### Changed

- Pinned `flatbuffers` and `msgpack-c`, which were previously tracking
  floating `master`/`c_master` branches, to explicit release tags
  (`v25.12.19`, `c-7.0.1`) for reproducible builds.
