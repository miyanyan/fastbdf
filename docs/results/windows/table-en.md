# Windows · 600-second synthetic recordings

Median of 7 warm-cache runs in milliseconds. Random reads show P95 latency in microseconds.
Open + close includes header parsing and any automatic loading, with no explicit waveform request.

| Format | Workload | fastbdf C++ | fastbdf Python | edfio | pyEDFlib | MNE | EDFlib |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: |
| EDF | Open + close | 0.071 | 0.068 | 0.765 | 0.110 | 2.307 | 0.077 |
| EDF | First 10 s | 0.215 | 0.199 | 1.820 | 15.889 | 3.319 | 15.588 |
| EDF | Full recording | 10.635 | 10.770 | 59.149 | 1012.013 | 55.655 | 993.047 |
| EDF | Random 64 samples, P95 (µs) | 12.42 | 13.43 | 44.39 | 17.69 | — | 14.40 |
| EDF | Random session | 0.551 | 0.647 | 3.102 | 0.808 | — | 0.689 |
| EDF | Plus annotations | 3.716 | 5.798 | 3.729 | 11.437 | 24.316 | 9.504 |
| EDF | Write + finalize | 24.320 | 24.627 | 96.827 | 204.392 | 158.093 | 58.066 |
| BDF | Open + close | 0.088 | 0.066 | 236.977 | 0.070 | 2.229 | 0.070 |
| BDF | First 10 s | 0.289 | 0.364 | 235.830 | 17.718 | 3.672 | 17.947 |
| BDF | Full recording | 13.708 | 13.310 | 277.925 | 1111.262 | 81.972 | 1155.428 |
| BDF | Random 64 samples, P95 (µs) | 15.90 | 19.56 | 16.40 | 20.30 | — | 15.76 |
| BDF | Random session | 0.565 | 0.763 | 237.332 | 0.806 | — | 0.749 |
| BDF | Plus annotations | 3.835 | 5.974 | 238.256 | 12.433 | 47.999 | 10.490 |
| BDF | Write + finalize | 29.355 | 28.939 | 165.416 | 205.392 | 222.316 | 83.904 |
