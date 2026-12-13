# Linux (WSL2) · Seven interfaces on 10-minute synthetic recordings

[Interactive charts](https://blog.miyan.site/fastbdf/benchmarks/?lang=en&platform=linux) · [Method and environment](../../../benchmarks/comparison/README.md) · [Synthetic timings](comparison.json) · [Public timings](public.json) · [Windows](windows/table-en.md)

Times are medians in milliseconds except for random reads, which report P95 in microseconds across 448 requests per interface and format. Each session includes open, 64 requests and close. A dash marks unavailable digital codes in MNE. BioSig decodes the full file on the first digital request. edfio loads BDF samples on open.

| Format | Workload | fastbdf C++ | fastbdf Python | edfio | pyEDFlib | MNE | EDFlib | BioSig |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| EDF | Open + close | 0.013 | 0.015 | 0.221 | 0.019 | 1.516 | 0.026 | 0.527 |
| EDF | First 10 s | 0.087 | 0.121 | 0.782 | 7.028 | 2.088 | 1.531 | 0.965 |
| EDF | Full recording | 13.873 | 13.444 | 23.745 | 372.931 | 39.957 | 98.123 | 40.224 |
| EDF | Random 64 samples, P95 (µs) | 0.66 | 1.34 | 15.31 | 7.74 | — | 1.35 | 0.60 |
| EDF | Random session | 0.041 | 0.094 | 0.988 | 0.515 | — | 0.093 | 84.007 |
| EDF | Plus annotations | 0.273 | 0.366 | 1.567 | 2.228 | 9.285 | 1.419 | 0.984 |
| EDF | Write + finalize | 26.603 | 25.481 | 25.686 | 147.449 | 73.238 | 46.350 | 39.140 |
| BDF | Open + close | 0.013 | 0.015 | 191.024 | 0.018 | 1.671 | 0.025 | 0.490 |
| BDF | First 10 s | 0.137 | 0.184 | 192.554 | 9.470 | 2.583 | 1.986 | 0.988 |
| BDF | Full recording | 17.648 | 16.711 | 211.386 | 539.762 | 53.394 | 124.595 | 38.477 |
| BDF | Random 64 samples, P95 (µs) | 0.69 | 1.52 | 16.95 | 9.78 | — | 1.35 | 0.71 |
| BDF | Random session | 0.043 | 0.103 | 188.434 | 0.541 | — | 0.097 | 84.094 |
| BDF | Plus annotations | 0.261 | 0.358 | 190.044 | 2.770 | 20.164 | 1.790 | 0.978 |
| BDF | Write + finalize | 30.060 | 29.252 | 84.978 | 170.373 | 133.682 | 61.374 | 47.711 |
