# Windows · 600-second synthetic recordings

Median of 7 warm-cache runs in milliseconds. Random reads show P95 latency in microseconds.
Open + close includes header parsing and any automatic loading, with no explicit waveform request.

| Format | Workload | fastbdf C++ | fastbdf Python | edfio | pyEDFlib | MNE | EDFlib |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: |
| EDF | Open + close | 0.070 | 0.058 | 0.544 | 0.071 | 2.320 | 0.070 |
| EDF | First 10 s | 0.228 | 0.216 | 1.433 | 15.297 | 3.237 | 15.261 |
| EDF | Full recording | 10.340 | 10.856 | 57.822 | 950.068 | 52.821 | 961.682 |
| EDF | Random 64 samples, P95 (µs) | 12.20 | 13.76 | 37.53 | 20.26 | — | 13.86 |
| EDF | Random session | 0.546 | 0.668 | 2.228 | 0.832 | — | 0.663 |
| EDF | Plus annotations | 3.716 | 4.085 | 3.043 | 11.616 | 18.378 | 9.357 |
| EDF | Write + finalize | 25.102 | 24.635 | 94.604 | 179.245 | 152.618 | 57.253 |
| BDF | Open + close | 0.069 | 0.075 | 236.978 | 0.072 | 2.278 | 0.071 |
| BDF | First 10 s | 0.291 | 0.377 | 236.442 | 17.917 | 3.756 | 17.523 |
| BDF | Full recording | 13.716 | 13.909 | 276.370 | 1105.725 | 86.313 | 1112.733 |
| BDF | Random 64 samples, P95 (µs) | 16.03 | 17.06 | 16.50 | 18.17 | — | 18.30 |
| BDF | Random session | 0.576 | 0.674 | 237.724 | 0.799 | — | 0.792 |
| BDF | Plus annotations | 3.805 | 4.124 | 238.382 | 12.964 | 50.086 | 11.820 |
| BDF | Write + finalize | 29.010 | 29.084 | 167.234 | 210.417 | 221.530 | 78.403 |
