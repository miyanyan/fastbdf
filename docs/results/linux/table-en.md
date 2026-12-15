# Linux (WSL2) · 600-second synthetic recordings

Median of 7 warm-cache runs in milliseconds. Random reads show P95 latency in microseconds.
Open + close includes header parsing and any automatic loading, with no explicit waveform request.

| Format | Workload | fastbdf C++ | fastbdf Python | edfio | pyEDFlib | MNE | EDFlib | BioSig |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| EDF | Open + close | 0.012 | 0.029 | 0.154 | 0.019 | 1.466 | 0.026 | 0.435 |
| EDF | First 10 s | 0.089 | 0.107 | 0.748 | 5.772 | 2.019 | 1.529 | 0.917 |
| EDF | Full recording | 7.424 | 7.205 | 110.434 | 346.011 | 40.841 | 90.850 | 44.218 |
| EDF | Random 64 samples, P95 (µs) | 0.63 | 1.20 | 14.90 | 2.58 | — | 1.20 | 0.47 |
| EDF | Random session | 0.039 | 0.091 | 0.956 | 0.174 | — | 0.090 | 89.615 |
| EDF | Plus annotations | 0.254 | 0.336 | 1.507 | 2.140 | 10.075 | 1.379 | 0.929 |
| EDF | Write + finalize | 24.450 | 24.599 | 39.458 | 144.647 | 130.670 | 47.097 | 50.832 |
| BDF | Open + close | 0.013 | 0.014 | 250.000 | 0.019 | 1.992 | 0.026 | 0.460 |
| BDF | First 10 s | 0.129 | 0.155 | 253.896 | 8.921 | 3.623 | 2.090 | 0.922 |
| BDF | Full recording | 9.277 | 8.925 | 265.725 | 513.055 | 55.457 | 116.579 | 49.417 |
| BDF | Random 64 samples, P95 (µs) | 0.66 | 1.20 | 9.60 | 3.08 | — | 1.25 | 0.51 |
| BDF | Random session | 0.041 | 0.088 | 251.844 | 0.200 | — | 0.085 | 98.661 |
| BDF | Plus annotations | 0.261 | 0.331 | 246.194 | 2.823 | 22.664 | 1.790 | 0.986 |
| BDF | Write + finalize | 29.165 | 28.271 | 86.687 | 162.003 | 128.423 | 62.828 | 64.421 |
