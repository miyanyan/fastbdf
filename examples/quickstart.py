import fastbdf
import numpy as np

signals = [
    fastbdf.Signal("EEG", sample_rate_hz=4, unit="uV"),
    fastbdf.Signal("Temp", sample_rate_hz=1, unit="C"),
]
info = fastbdf.RecordingInfo(signals, format=fastbdf.Format.bdf_plus)
with fastbdf.Writer("example.bdf", info) as writer:
    writer.write_signals(
        [np.array([-200, 0, 200, 400], np.int32), np.array([20], np.int16)]
    )
    writer.add_event(0.25, "stimulus")

with fastbdf.Reader("example.bdf") as reader:
    eeg, temp = reader.read_physical_window(["EEG", "Temp"], start_s=0, stop_s=1)
    event = reader.events[0]
    print(f"{eeg.size} EEG samples, {temp.size} temperature sample, {event.text}")
    assert (eeg.size, temp.size) == (4, 1)
    assert event.text == "stimulus"
