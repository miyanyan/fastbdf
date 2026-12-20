#pragma once

#include <cstdint>

#include <fastbdf/types.hpp>

// Python keeps the file statistics alongside the metadata even after close().
struct PythonRecordingInfo : fastbdf::RecordingInfo
{
    std::uint64_t record_count{};
    std::int64_t declared_record_count{-1};
    std::uint64_t ignored_tail_bytes{};
    bool discontinuous{};
};
