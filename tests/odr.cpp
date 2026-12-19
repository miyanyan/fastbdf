#include <chrono>

#include <fastbdf/fastbdf.hpp>

std::chrono::nanoseconds default_record_duration()
{
    return fastbdf::RecordingInfo{}.record_duration;
}
