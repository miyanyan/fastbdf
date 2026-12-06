#pragma once

#include <cstddef>

namespace fastbdf::detail::edflib_limits
{

// The byte limit depends on the sample width (EDF 16-bit, BDF 24-bit).
inline constexpr std::size_t samples_per_record_limit = 5 * 1024 * 1024;

} // namespace fastbdf::detail::edflib_limits
