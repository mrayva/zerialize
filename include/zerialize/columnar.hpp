#pragma once

#include <zerialize/concepts.hpp>
#include <zerialize/translate.hpp>
#include <functional>
#include <string>
#include <vector>
#include <stdexcept>

namespace zerialize {

/*
 * columnar.hpp
 * ------------
 * Generic, format-agnostic conversion between row-oriented and
 * column-oriented (columnar/SoA) shapes of the same tabular data, built on
 * the same Reader/Writer bridge translate.hpp uses (write_value()) rather
 * than an intermediate tree (dyn::Value is serialize-only and has no read
 * API - see dynamic.hpp - so it isn't a fit here anyway).
 *
 * Row shape:      [ {col1: v, col2: v, ...}, {col1: v, col2: v, ...}, ... ]
 * Columnar shape: { col1: [v, v, ...], col2: [v, v, ...], ... }
 *
 * This is deliberately strict, not best-effort: a columnar record must have
 * every field be an array, and all of those arrays must be the same
 * length (this is exactly the shape pg_zerialize's rows_to_<fmt>_columnar()
 * produces - see zerialize's own consumers). A row-array must have every
 * element be an object, and every object must have the same set of field
 * names. Anything else throws std::runtime_error with a message identifying
 * what was wrong and, where applicable, which row/column - malformed input
 * should fail loudly rather than silently produce a mismatched or
 * partially-converted result.
 *
 * Empty input is the one place both directions agree on a shape with no
 * information to recover: an empty array of rows collapses to an empty
 * object ({}), and an empty object expands to an empty array ([]) - not an
 * error, matching the same empty-input convention pg_zerialize's own
 * columnar batch encoder already established.
 *
 * Provides:
 *   - `write_expanded_columnar(v, w)` / `write_collapsed_columnar(v, w)`:
 *     the low-level Reader -> Writer primitives, mirroring write_value()'s
 *     role in translate.hpp.
 *   - `expand_columnar<DstP>(src)` / `collapse_columnar<DstP>(src)`:
 *     convenience wrappers mirroring translate<DstP>(src) - build a
 *     DstP::Deserializer directly, so a caller with a columnar-shaped
 *     MsgPack reader can get back a row-shaped MsgPack (or JSON, or any
 *     other protocol) deserializer in one call.
 */

// ==== expand: columnar map -> array of row-objects ======================
template<class V, class W>
inline void write_expanded_columnar(const V& v, W& w) {
    if (!v.isMap()) {
        throw std::runtime_error(
            "write_expanded_columnar: root value must be an object (columnar record), "
            "not an array or scalar");
    }

    // First pass: collect column names, validate every field is an array,
    // and that all arrays share the same length N. For each column, also
    // build a "write my current row's value into w, then advance" closure,
    // captured exactly once here rather than re-fetching v[key][i] fresh for
    // every row in the emission loop below - that re-fetch is an O(n^2*m)
    // antipattern (every format except Flex re-scans the map from the start
    // per v[key] call, and every format except Flex/Zera re-walks the array
    // from the start per [i] call), the same antipattern mapEntries()'s own
    // docstring in translate.hpp documents and works around for the map
    // side. A protocol's per-column value type isn't guaranteed to be the
    // same C++ type as V itself (e.g. Flex's FlexDeserializer vs. its own
    // FlexValue sub-view), so there's no single concrete type to store a
    // heterogeneous column list as directly - std::function<void(W&)>
    // type-erases each column's own closure (which itself captures a
    // concretely-typed, sequential elements() iterator when available, or a
    // concretely-typed copy of the column value plus a running index
    // otherwise) into one homogeneous vector.
    std::vector<std::string> keys;
    std::vector<std::function<void(W&)>> column_writers;
    std::size_t n = 0;
    bool first_column = true;

    auto note_column = [&](std::string_view key, auto&& value) {
        if (!value.isArray()) {
            throw std::runtime_error(
                "write_expanded_columnar: field \"" + std::string(key) +
                "\" is not an array - every field of a columnar record must be "
                "an array of per-row values");
        }
        const std::size_t size = value.arraySize();
        if (first_column) {
            n = size;
            first_column = false;
        } else if (size != n) {
            throw std::runtime_error(
                "write_expanded_columnar: column \"" + std::string(key) + "\" has " +
                std::to_string(size) + " value(s), but an earlier column has " +
                std::to_string(n) +
                " - every column in a columnar record must be the same length");
        }
        keys.emplace_back(key);

        // Sequential O(n) single-pass walk when the format provides one
        // (msgpack/CBOR/Ion/BEVE); fall back to indexed access only when it
        // doesn't (Flex/Zera today, both already genuinely O(1) per index,
        // so this fallback is never worse than before this fix).
        if constexpr (requires { value.elements(); }) {
            column_writers.push_back(
                [it = value.elements().begin()](W& out) mutable {
                    write_value(*it, out);
                    ++it;
                });
        } else {
            column_writers.push_back(
                [value, i = std::size_t{0}](W& out) mutable {
                    write_value(value[i], out);
                    ++i;
                });
        }
    };

    if constexpr (requires { v.mapEntries(); }) {
        for (auto&& entry : v.mapEntries()) note_column(entry.key, entry.value);
    } else {
        for (std::string_view k : v.mapKeys()) note_column(k, v[k]);
    }

    w.begin_array(n);
    for (std::size_t i = 0; i < n; ++i) {
        w.begin_map(keys.size());
        for (std::size_t c = 0; c < keys.size(); ++c) {
            w.key(keys[c]);
            column_writers[c](w);
        }
        w.end_map();
    }
    w.end_array();
}

// ==== collapse: array of row-objects -> columnar map =====================
template<class V, class W>
inline void write_collapsed_columnar(const V& v, W& w) {
    if (!v.isArray()) {
        throw std::runtime_error(
            "write_collapsed_columnar: root value must be an array of row-objects, "
            "not an object or scalar");
    }

    const std::size_t n = v.arraySize();
    if (n == 0) {
        w.begin_map(0);
        w.end_map();
        return;
    }

    // Column order/key set comes from row 0; every other row is validated
    // against it up front (same key count, same keys present) before any
    // output is written - binary Writers generally can't roll back a
    // partially-written document, so a mismatch found mid-emission would
    // leave a corrupt result.
    //
    // Validated via one sequential O(n) walk when the format provides one
    // (elements()) instead of the O(n) *linear-skip* v[i] re-done from
    // scratch for every row (an O(n^2) walk overall) - Flex/Zera fall back
    // to v[i], already genuinely O(1) per index.
    std::vector<std::string> keys;
    auto validate_row = [&](std::size_t i, auto&& row) {
        if (!row.isMap()) {
            throw std::runtime_error(
                "write_collapsed_columnar: row " + std::to_string(i) + " is not an object");
        }
        if (i == 0) {
            if constexpr (requires { row.mapEntries(); }) {
                for (auto&& entry : row.mapEntries()) keys.emplace_back(entry.key);
            } else {
                for (std::string_view k : row.mapKeys()) keys.emplace_back(k);
            }
            return;
        }
        std::size_t row_field_count = 0;
        if constexpr (requires { row.mapEntries(); }) {
            for (auto&& /*unused*/ _ : row.mapEntries()) (void)_, ++row_field_count;
        } else {
            for (auto&& /*unused*/ _ : row.mapKeys()) (void)_, ++row_field_count;
        }
        if (row_field_count != keys.size()) {
            throw std::runtime_error(
                "write_collapsed_columnar: row " + std::to_string(i) + " has " +
                std::to_string(row_field_count) + " field(s), but row 0 has " +
                std::to_string(keys.size()) +
                " - every row must have the same set of fields");
        }
        for (const auto& key : keys) {
            if (!row.contains(key)) {
                throw std::runtime_error(
                    "write_collapsed_columnar: row " + std::to_string(i) +
                    " is missing field \"" + key + "\" (present in row 0)");
            }
        }
    };

    if constexpr (requires { v.elements(); }) {
        std::size_t i = 0;
        for (auto&& row : v.elements()) validate_row(i++, row);
    } else {
        for (std::size_t i = 0; i < n; ++i) validate_row(i, v[i]);
    }

    // Column-major emission: for each key, one fresh sequential O(n) walk.
    // elements() is cheap to (re)construct - it only reads the array header,
    // not a full walk - so M separate O(n) walks cost O(n*m) total, not
    // O(n^2*m) as the original v[i][key] re-indexing (repeated per key, per
    // row) did.
    w.begin_map(keys.size());
    for (const auto& key : keys) {
        w.key(key);
        w.begin_array(n);
        if constexpr (requires { v.elements(); }) {
            for (auto&& row : v.elements()) write_value(row[key], w);
        } else {
            for (std::size_t i = 0; i < n; ++i) write_value(v[i][key], w);
        }
        w.end_array();
    }
    w.end_map();
}

// ==== Convenience: Reader -> destination Protocol, same pattern as
// translate<DstP>() in translate.hpp. ======================================

template<class DstP, class SrcV>
requires Protocol<DstP> && Reader<SrcV>
inline typename DstP::Deserializer expand_columnar(const SrcV& src) {
    using Root   = typename DstP::RootSerializer;
    using Writer = typename DstP::Serializer;

    Root   rs{};
    Writer w{rs};
    write_expanded_columnar(src, w);

    ZBuffer out = rs.finish();
    if constexpr (requires { out.to_vector_copy(); }) {
        return typename DstP::Deserializer(out.to_vector_copy());
    } else {
        return typename DstP::Deserializer(
            reinterpret_cast<const std::uint8_t*>(out.data()), out.size());
    }
}

template<class DstP, class SrcV>
requires Protocol<DstP> && Reader<SrcV>
inline typename DstP::Deserializer collapse_columnar(const SrcV& src) {
    using Root   = typename DstP::RootSerializer;
    using Writer = typename DstP::Serializer;

    Root   rs{};
    Writer w{rs};
    write_collapsed_columnar(src, w);

    ZBuffer out = rs.finish();
    if constexpr (requires { out.to_vector_copy(); }) {
        return typename DstP::Deserializer(out.to_vector_copy());
    } else {
        return typename DstP::Deserializer(
            reinterpret_cast<const std::uint8_t*>(out.data()), out.size());
    }
}

} // namespace zerialize
