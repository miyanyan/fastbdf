# Linux (WSL2) · 600-second synthetic recordings

Median of 7 warm-cache runs in milliseconds. Random reads show P95 latency in microseconds.
Open + close includes header parsing and any automatic loading, with no explicit waveform request.

| Format | Workload | fastbdf C++ | fastbdf Python | edfio | pyEDFlib | MNE | EDFlib | BioSig |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| EDF | Open + close | 0.012 | 0.015 | 0.158 | 0.026 | 1.467 | 0.026 | 0.423 |
| EDF | First 10 s | 0.089 | 0.121 | 0.965 | 5.803 | 2.070 | 1.367 | 0.947 |
| EDF | Full recording | 8.057 | 8.757 | 109.983 | 350.530 | 41.672 | 90.185 | 44.742 |
| EDF | Random 64 samples, P95 (µs) | 0.65 | 1.19 | 14.44 | 2.55 | — | 1.14 | 0.58 |
| EDF | Random session | 0.039 | 0.094 | 0.950 | 0.174 | — | 0.078 | 92.799 |
| EDF | Plus annotations | 0.273 | 0.341 | 1.403 | 2.188 | 11.002 | 1.287 | 0.919 |
| EDF | Write + finalize | 26.729 | 25.524 | 40.936 | 144.429 | 81.618 | 46.471 | 50.307 |
| BDF | Open + close | 0.012 | 0.015 | 252.787 | 0.019 | 1.493 | 0.025 | 0.449 |
| BDF | First 10 s | 0.127 | 0.181 | 249.823 | 8.587 | 3.746 | 1.817 | 0.918 |
| BDF | Full recording | 9.745 | 9.832 | 259.269 | 519.741 | 55.195 | 109.047 | 47.905 |
| BDF | Random 64 samples, P95 (µs) | 0.65 | 1.15 | 9.83 | 3.16 | — | 1.33 | 0.51 |
| BDF | Random session | 0.039 | 0.087 | 249.520 | 0.204 | — | 0.092 | 98.219 |
| BDF | Plus annotations | 0.263 | 0.342 | 249.576 | 2.542 | 24.781 | 1.798 | 0.940 |
| BDF | Write + finalize | 29.669 | 29.170 | 88.875 | 158.723 | 131.106 | 64.448 | 64.776 |
