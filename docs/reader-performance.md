# 全量读取和波形浏览性能

[跨库基准](../benchmarks/comparison/README.md)按文件比较读写耗时。下面的独立实验测试滚动、跳转和并发读取，便于分析交互式浏览的延迟。

## 读取方式

- **解码**。按通道标定选择普通增益或极端范围的插值公式，保留数字截断和物理端点。
- **交互 I/O**。从大型记录读取少数相邻通道时，按文件偏移判断能否合并为一次读取，保留每个通道的独立采样边界。
- **输出分配**。回放脚本使用返回数组的接口，计时包含返回数组的分配。跨库基准在计时前准备调用方可复用的缓冲区。

## 复现

在同一份文件上对照结果指纹和文件指纹。并发模式由两个线程共用一个打开的 Reader，后台重复读完所有通道，前台持续随机跳转。

```sh
pixi run --locked download-data sleep-edf biosemi
pixi run --locked -e mne install-binding
pixi run --locked -e mne python benchmarks/reader_workloads.py .cache/datasets/sleep-edf/SC4001E0-PSG.edf .cache/datasets/biosemi/sub-001_task-26ByBiosemi_eeg.bdf --json single.json
pixi run --locked -e mne python benchmarks/reader_workloads.py .cache/datasets/biosemi/sub-001_task-26ByBiosemi_eeg.bdf --concurrent --repeats 18 --json shared.json
```

纯解码基准随原生 benchmark 一起构建。

```sh
fastbdf_bench --benchmark_filter=^decode/ --benchmark_repetitions=7 --benchmark_report_aggregates_only=true
```
