#pragma once

#include <cstdint>

#include <nanobind/nanobind.h>

#include <fastbdf/types.hpp>

// Python keeps the file statistics alongside the metadata even after close().
struct PythonRecordingInfo : fastbdf::RecordingInfo
{
    std::uint64_t record_count{};
    std::int64_t declared_record_count{-1};
    std::uint64_t ignored_tail_bytes{};
    bool discontinuous{};
    bool read_only{};

    static PythonRecordingInfo snapshot(const fastbdf::RecordingInfo& info, std::uint64_t count, std::int64_t declared,
                                        std::uint64_t tail = 0, bool has_gaps = false)
    {
        return {info, count, declared, tail, has_gaps, true};
    }

    fastbdf::RecordingInfo& writable()
    {
        if (read_only) throw nanobind::attribute_error("Recording metadata snapshots are read-only");
        return *this;
    }
};
