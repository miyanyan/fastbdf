# BioSemi test recordings

These two classic BDF excerpts come from Zhao Xiangyue et al.,
[26 By Biosemi, OpenNeuro ds005284 v1.0.0](https://doi.org/10.18112/openneuro.ds005284.v1.0.0).
The [dataset metadata](https://github.com/OpenNeuroDatasets/ds005284/blob/1.0.0/dataset_description.json)
lists [CC0 1.0](https://creativecommons.org/publicdomain/zero/1.0/) for the data.
The excerpts are also distributed under CC0 1.0.

| File | Source interval | Trigger behavior in the low 16 bits of Status |
| --- | --- | --- |
| [pulses.bdf](biosemi/pulses.bdf) | [7 s, 9 s) | Fourteen pulses of code 64, including single-sample pulses on both sides of the record boundary. |
| [sustained.bdf](biosemi/sustained.bdf) | [121 s, 123 s) | Code 54 starts at zero-based sample 937 and stays high across the boundary at sample 1024. |

Each file contains two one-second records at 1024 Hz. To reproduce the
excerpts, take the indicated records from
[`sub-001_task-26ByBiosemi_eeg.bdf`](https://github.com/OpenNeuroDatasets/ds005284/blob/1.0.0/sub-001/eeg/sub-001_task-26ByBiosemi_eeg.bdf).
Keep the signal header fields and packed 24-bit sample blocks for A1, B32
and Status (zero-based channels 0, 63 and 64), in that order. Replace the
patient and recording fields with spaces and the start date and time with
`01.01.00` and `00.00.00`. Set the header length to 1024 bytes, the record
count to 2 and the signal count to 3.

| File | SHA-256 |
| --- | --- |
| Source | `a3dcbdc69c5cd2b47c19cd2fcbe27ddbca0baa3deca6881b37e8e02fed970cda` |
| pulses.bdf | `86b1aedf3ff4439f2b6cf2657b52977b8e4f7910531ea5bc54d13949eb559665` |
| sustained.bdf | `59ea5bd50ff349b54fe952624c8a3e02a8167c59fde9e438aafa47652dce6760` |
