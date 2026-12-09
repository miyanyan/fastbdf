#include <fastbdf/fastbdf.hpp>

void add_eeg_signal(fastbdf::RecordingInfo& info)
{
    info.add_signal({.label = "EEG", .unit = "uV", .samples_per_record = 3});
}
