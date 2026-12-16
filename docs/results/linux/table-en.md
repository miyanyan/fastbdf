# Linux (WSL2) · 600-second synthetic recordings

Median of 7 warm-cache runs in milliseconds. Random reads show P95 latency in microseconds.
Open + close includes header parsing and any automatic loading, with no explicit waveform request.

| Format | Workload | fastbdf C++ | fastbdf Python | edfio | pyEDFlib | MNE | EDFlib | BioSig |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| EDF | Open + close | 0.015 | 0.015 | 0.158 | 0.034 | 1.540 | 0.027 | 0.461 |
| EDF | First 10 s | 0.109 | 0.109 | 0.659 | 5.755 | 2.118 | 1.441 | 0.952 |
| EDF | Full recording | 6.682 | 7.114 | 106.825 | 345.137 | 42.458 | 86.137 | 45.020 |
| EDF | Random 64 samples, P95 (µs) | 0.64 | 1.18 | 14.38 | 3.06 | — | 1.16 | 0.51 |
| EDF | Random session | 0.040 | 0.083 | 0.908 | 0.194 | — | 0.087 | 92.211 |
| EDF | Plus annotations | 0.248 | 0.332 | 1.474 | 2.102 | 9.562 | 1.274 | 0.915 |
| EDF | Write + finalize | 23.459 | 23.770 | 37.660 | 139.760 | 80.421 | 44.028 | 51.020 |
| BDF | Open + close | 0.012 | 0.015 | 248.460 | 0.019 | 1.528 | 0.026 | 0.433 |
| BDF | First 10 s | 0.145 | 0.173 | 252.115 | 8.562 | 3.775 | 1.860 | 0.930 |
| BDF | Full recording | 8.600 | 9.231 | 265.031 | 513.345 | 53.597 | 108.170 | 48.761 |
| BDF | Random 64 samples, P95 (µs) | 0.65 | 1.19 | 9.68 | 3.06 | — | 1.25 | 0.48 |
| BDF | Random session | 0.040 | 0.089 | 248.662 | 0.204 | — | 0.085 | 96.339 |
| BDF | Plus annotations | 0.249 | 0.336 | 244.336 | 2.540 | 22.190 | 1.710 | 0.937 |
| BDF | Write + finalize | 26.743 | 27.401 | 109.312 | 165.397 | 151.238 | 59.552 | 64.168 |
