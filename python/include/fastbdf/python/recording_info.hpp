#pragma once

#include <cstdint>
#include <vector>

#include <nanobind/nanobind.h>
#include <nanobind/stl/vector.h>

#include <fastbdf/types.hpp>

// Python keeps the file statistics alongside the metadata even after close().
struct PythonRecordingInfo : fastbdf::RecordingInfo
{
    std::uint64_t record_count{};
    std::int64_t declared_record_count{-1};
    std::uint64_t ignored_tail_bytes{};
    bool discontinuous{};
};

// Adding a signal may reallocate the vector. No Python object should borrow its elements.
inline nanobind::typed<nanobind::tuple, fastbdf::SignalSpec, nanobind::ellipsis> signal_snapshot(
    const std::vector<fastbdf::SignalSpec>& signals)
{
    return nanobind::tuple(nanobind::cast(signals, nanobind::rv_policy::copy));
}
