# Windows 11 · Six interfaces on 10-minute synthetic recordings

[Interactive charts](https://blog.miyan.site/fastbdf/benchmarks/?lang=en&platform=windows) · [Method and environment](../../../../benchmarks/comparison/README.md) · [Synthetic timings](comparison.json) · [Public timings](public.json) · [Linux](../table-en.md)

Times are medians in milliseconds except for random reads, which report P95 in microseconds across 448 requests per interface and format. Each session includes open, 64 requests and close. A dash marks unavailable digital codes in MNE. edfio loads BDF samples on open. This build used MSVC 19.51 and the default Windows allocator. BioSig was unavailable.

| Format | Workload | fastbdf C++ | fastbdf Python | edfio | pyEDFlib | MNE | EDFlib |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: |
| EDF | Open + close | 0.148 | 0.112 | 0.635 | 0.075 | 2.495 | 0.121 |
| EDF | First 10 s | 0.616 | 0.383 | 2.284 | 20.490 | 3.812 | 16.101 |
| EDF | Full recording | 24.432 | 18.820 | 71.511 | 1017.427 | 53.044 | 1018.730 |
| EDF | Random 64 samples, P95 (µs) | 15.36 | 18.10 | 26.06 | 27.50 | — | 16.66 |
| EDF | Random session | 0.618 | 0.726 | 2.284 | 1.218 | — | 0.811 |
| EDF | Plus annotations | 4.849 | 4.319 | 3.221 | 11.369 | 20.421 | 9.698 |
| EDF | Write + finalize | 30.108 | 24.813 | 96.170 | 210.905 | 178.285 | 73.776 |
| BDF | Open + close | 0.109 | 0.128 | 241.798 | 0.127 | 2.425 | 0.076 |
| BDF | First 10 s | 0.464 | 0.637 | 246.460 | 19.710 | 3.963 | 20.169 |
| BDF | Full recording | 20.997 | 24.254 | 297.271 | 1187.103 | 87.782 | 1225.405 |
| BDF | Random 64 samples, P95 (µs) | 14.84 | 19.16 | 20.86 | 29.26 | — | 21.10 |
| BDF | Random session | 0.588 | 0.691 | 242.659 | 1.256 | — | 0.985 |
| BDF | Plus annotations | 4.090 | 4.309 | 246.035 | 13.857 | 57.268 | 15.141 |
| BDF | Write + finalize | 29.720 | 28.696 | 177.474 | 246.009 | 243.887 | 133.419 |
