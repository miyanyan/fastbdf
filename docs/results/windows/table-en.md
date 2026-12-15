# Windows · 600-second synthetic recordings

Median of 7 warm-cache runs in milliseconds. Random reads show P95 latency in microseconds.
Open + close includes header parsing and any automatic loading, with no explicit waveform request.

| Format | Workload | fastbdf C++ | fastbdf Python | edfio | pyEDFlib | MNE | EDFlib |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: |
| EDF | Open + close | 0.083 | 0.063 | 0.553 | 0.073 | 2.471 | 0.223 |
| EDF | First 10 s | 0.252 | 0.234 | 1.512 | 15.314 | 3.266 | 16.486 |
| EDF | Full recording | 13.126 | 11.484 | 58.560 | 959.943 | 54.589 | 1030.522 |
| EDF | Random 64 samples, P95 (µs) | 12.86 | 19.36 | 22.73 | 14.89 | — | 17.27 |
| EDF | Random session | 0.576 | 0.712 | 2.114 | 0.750 | — | 0.794 |
| EDF | Plus annotations | 3.871 | 4.611 | 3.034 | 11.701 | 18.932 | 9.865 |
| EDF | Write + finalize | 25.367 | 25.258 | 94.427 | 186.860 | 147.783 | 62.425 |
| BDF | Open + close | 0.076 | 0.061 | 246.208 | 0.073 | 2.275 | 0.069 |
| BDF | First 10 s | 0.384 | 0.264 | 244.979 | 18.321 | 3.690 | 18.175 |
| BDF | Full recording | 17.678 | 14.481 | 290.741 | 1152.177 | 84.741 | 1158.755 |
| BDF | Random 64 samples, P95 (µs) | 17.16 | 16.55 | 32.26 | 22.36 | — | 16.86 |
| BDF | Random session | 0.607 | 0.675 | 253.428 | 1.090 | — | 0.793 |
| BDF | Plus annotations | 3.872 | 4.506 | 275.318 | 13.057 | 49.583 | 11.460 |
| BDF | Write + finalize | 29.930 | 29.120 | 172.071 | 217.550 | 232.437 | 77.701 |
