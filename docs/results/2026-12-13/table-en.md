# Seven interfaces on 10-minute synthetic recordings

[Interactive charts](https://blog.miyan.site/fastbdf/benchmarks/?lang=en) · [Method and environment](../../../benchmarks/comparison/README.md) · [Raw results](comparison.json)

Times are medians in milliseconds except for random reads, which report P95 in microseconds across 448 requests per interface and format. Each session includes open, 64 requests and close. A dash marks unavailable digital codes in MNE. BioSig decodes the full file on the first digital request. edfio loads BDF samples on open.

| Format | Workload | fastbdf C++ | fastbdf Python | edfio | pyEDFlib | MNE | EDFlib | BioSig |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| EDF | Open + close | 0.013 | 0.015 | 0.139 | 0.022 | 1.499 | 0.027 | 0.425 |
| EDF | First 10 s | 0.101 | 0.120 | 1.998 | 7.668 | 2.043 | 1.753 | 0.990 |
| EDF | Full recording | 13.233 | 13.542 | 80.154 | 414.797 | 42.232 | 96.211 | 51.921 |
| EDF | Random 64 samples, P95 (µs) | 0.66 | 1.36 | 17.34 | 8.04 | — | 1.22 | 0.64 |
| EDF | Random session | 0.041 | 0.105 | 1.040 | 0.504 | — | 0.083 | 95.226 |
| EDF | Plus annotations | 0.253 | 0.335 | 1.466 | 2.274 | 10.509 | 1.308 | 0.947 |
| EDF | Write + finalize | 25.282 | 25.171 | 41.081 | 143.892 | 88.450 | 45.119 | 51.787 |
| BDF | Open + close | 0.012 | 0.015 | 254.757 | 0.042 | 2.197 | 0.025 | 0.491 |
| BDF | First 10 s | 0.149 | 0.168 | 253.129 | 11.453 | 5.368 | 1.988 | 0.979 |
| BDF | Full recording | 16.500 | 16.200 | 314.271 | 624.650 | 58.905 | 118.767 | 56.838 |
| BDF | Random 64 samples, P95 (µs) | 0.69 | 1.37 | 13.51 | 8.73 | — | 1.32 | 0.64 |
| BDF | Random session | 0.043 | 0.102 | 249.156 | 0.532 | — | 0.089 | 102.362 |
| BDF | Plus annotations | 0.259 | 0.329 | 254.552 | 2.826 | 28.567 | 1.767 | 1.014 |
| BDF | Write + finalize | 30.064 | 29.741 | 86.100 | 171.694 | 161.927 | 62.220 | 66.352 |
