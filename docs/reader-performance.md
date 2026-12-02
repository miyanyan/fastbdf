# 全量读取和波形浏览性能

比较基线 `3d42d54` 与 `f5e7343`。同一台 Windows 11 x64 工作站（Ryzen 7 9700X、MSVC Release、Python 3.12.16、NumPy 2.5.5）分别构建两个 wheel。使用操作系统热缓存，保留各通道的采样率和物理单位。对每种请求回放，在计时外比较基线与候选版本的数组长度和全部输出字节的 SHA-256。两份输入文件的来源与指纹见[跨库对照](library-comparison.md)。

| 指标 | Sleep-EDF 基线 | Sleep-EDF 优化后 | BioSemi BDF 基线 | BioSemi BDF 优化后 |
|---|---:|---:|---:|---:|
| 打开并读全部通道前 10 秒，P95 / ms | 0.064 | 0.061 | 2.098 | 1.525 |
| 打开并读全部波形，中位数 / ms | 43.44 | 29.08 | 48.79 | 29.30 |
| 连续滚动，P95 / µs | 9.0 | 7.6 | 218.4 | 72.7 |
| 滚动中回看，P95 / µs | 8.9 | 7.5 | 217.0 | 73.0 |
| 相邻四通道随机跳转，P95 / µs | 15.9 | 14.7 | 224.7 | 78.5 |
| 分散四通道随机跳转，P95 / µs | 14.2 | 14.2 | 225.7 | 205.3 |

表中固定同一个逻辑 CPU，交错启动基线和候选，各六个独立进程，取各进程统计值的中位数。首屏每次重新打开文件，共 200 次，全量读取 12 次。浏览保持 Reader 打开，返回四条曲线的八秒窗口，每类 240 个请求。连续滚动步长 0.25 秒，回看按“前进两步、退一步、再前进”回放，随机跳转的种子为 2026。分散通道从首通道到末通道等距选取。Sleep-EDF 的首屏只有几十微秒，几微秒的差别对调度和背景负载敏感。

另用两个不绑定 CPU 的进程交替执行相同请求，去掉前四对预热。其余 60 对全量扫描的中位数在 Sleep-EDF 上为 43.33 → 28.94 ms，在 BioSemi 上为 48.14 → 28.82 ms。

**并发回放。** 在真实 BioSemi 文件上，两个 Python 线程共享同一个 Reader。后台连续全量读取 18 次，前台以固定种子反复随机跳转四个相邻通道。每版在默认 CPU 调度下运行四个独立进程，取中位数。后台平均每次扫描从 53.70 ms 降至 34.63 ms，前台请求 P95 从 282.8 µs 降至 111.1 µs。

## 耗时变化来自哪里

- **解码。** 每段样本按通道标定选择普通增益或极端范围的插值公式，保留数字截断和物理端点。小端平台读 BDF 时，首样本按三个字节解包，后续样本借用前一个样本的末字节完成四字节载入，右移后得到带符号的 24 位值。首尾均在传入缓冲区范围内。纯内存 Google Benchmark 中，每批 1024 个 BDF 物理样本的耗时在 MSVC 上从 1425 ns 降至 561 ns，在 WSL Ubuntu 的 GCC 13 上从 640 ns 降至 383 ns。
- **交互 I/O。** 从大型记录读取少数相邻通道时，按文件偏移判断能否合并为一次读取，保留每个通道的独立采样边界。BioSemi 的四通道八秒窗口若对齐记录，Windows 进程 I/O 计数从 32 次降为 8 次，两端都读 96 KiB。若起点后移 0.25 秒，读取从 36 次降为 9 次，读取量从 96 KiB 增至 108 KiB。
- **输出分配。** Python 返回数组的接口直接解码到每个通道各自拥有的未初始化缓冲区，完成填充后交给 NumPy。重复选择同一通道仍得到可独立修改的数组。在一次独立进程中，读取完整 BioSemi 文件的峰值工作集约为 203 MiB，两个版本接近。

## 复现

在目标版本构建绑定，用同一份脚本分别测量两个版本。脚本输出各负载的原始计时、摘要、文件指纹和结果指纹。并发模式由两个线程共用一个打开的 Reader，后台重复读完所有通道，前台持续随机跳转。

```sh
pixi run --locked -e mne install-binding
pixi run --locked -e mne python benchmarks/reader_workloads.py SC4001E0-PSG.edf sub-001_task-26ByBiosemi_eeg.bdf --json single.json
pixi run --locked -e mne python benchmarks/reader_workloads.py sub-001_task-26ByBiosemi_eeg.bdf --concurrent --repeats 18 --json shared.json
```

纯解码基准随原生 benchmark 一起构建。测旧版本时使用相同的 `benchmarks/bench.cpp` 配合旧版本头文件。

```sh
fastbdf_bench --benchmark_filter=^decode/ --benchmark_repetitions=7 --benchmark_report_aggregates_only=true
```
