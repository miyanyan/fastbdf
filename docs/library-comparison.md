# EDF/BDF 跨库对照

[跨库基准报告](../benchmarks/comparison/README.md)介绍了默认读取、内存映射和各库读写同一文件的计时方法。

## 文件互读

下表覆盖两个写入方向。fastbdf 分别用 C++ 和 Python Writer 生成文件，交给对应 Python 库读取。对照库也从数字样本新建文件，交给 fastbdf Reader 读取。

| 对照库（锁定环境） | EDF | BDF | EDF+C | BDF+C |
|---|---|---|---|---|
| edfio 0.4.18 | 双向 | 双向 | 双向 | 双向 |
| pyEDFlib 0.1.42 | 双向 | 双向 | 双向 | 双向 |

每个文件包含四条 0.5 秒记录，两个通道分别以 32 Hz 和 14 Hz 采样，物理单位为 µV（文件中写作 `uV`）和 V。波形包含 16 位或 24 位数字范围的两个端点及随记录变化的中间值。数字码逐点精确比较，物理值按标定公式独立计算，以 `rtol=2e-12, atol=1e-13` 在文件单位下比较。Plus 文件另核对两条事件的起点、UTF-8 描述、显式持续时间和缺失持续时间。

```sh
pixi run --locked -e mne test-binding
```

`python_interop` 是其中的跨库 CTest 用例。它使用临时生成的文件，覆盖随 PR 运行的 Windows 和 Linux 测试。

## BioSig 原生读取

Ubuntu 24.04 的 `libbiosig-dev`（包版本 2.6.0-1ubuntu1，运行库报告 3.0.2）能读取 fastbdf 写出的 EDF、BDF、EDF+C 和 BDF+C。两个读取器逐通道比较标签、采样率、原始数字码和标定后的物理值。BioSig 把 32 Hz 和 14 Hz 两路波形展开到 224 Hz 的共同网格，测试在每隔 7 个和 16 个网格点的位置比较原始样本。为保留数字量程端点，读取时关闭 BioSig 的溢出检测。

Plus 文件还核对事件文本、起点和持续时间。BioSig 在这组文件中把缺失持续时间读为零。此项对照覆盖从文件开头读取完整记录的路径。

```sh
sudo apt-get install libbiosig-dev libgtest-dev
cmake -S . -B build/biosig -DFASTBDF_BIOSIG=ON -DCMAKE_BUILD_TYPE=Release
cmake --build build/biosig
ctest --test-dir build/biosig --output-on-failure
```

## 按名称提取混合采样率的片段

假设已经打开上面的双通道文件，需要依次取得 `channel1` 和 `channel0` 在第 0.5 到 1.5 秒的波形。两个端点都落在原始采样时刻。下面的三个接口均能保留两个通道各自的 14 和 32 个物理样本。

| 已打开的读取器 | 调用方式 |
|---|---|
| fastbdf | `reader.read_physical(labels, fastbdf.TimeRange(0.5, 1.5), as_list=True)`，一次提交有序的通道名和时间窗。 |
| edfio | `[edf.get_signal(name).get_data_slice(0.5, 1.5) for name in labels]`，按名称取各通道后分别切片。 |
| pyEDFlib | 从 `reader.getSignalLabels()` 确定通道索引，再按各自采样率把窗口换算为样本。此例分别调用 `reader.readSignal(1, start=7, n=14)` 和 `reader.readSignal(0, start=16, n=32)`。 |

其中 `labels = ["channel1", "channel0"]`。fastbdf 和 edfio 都要求文件中的目标标签唯一。文件有重名时，fastbdf 的索引接口可以单独选中其中任意一个通道。

### 复用输出数组

假设 `reader` 是已打开的 `fastbdf.Reader`。先按每个通道的实际样本数分配数组，再一次填入两行。下次读取的通道顺序和样本数相同时，可以复用这些数组。

```python
import fastbdf
import numpy as np

labels = ["channel1", "channel0"]
window = fastbdf.TimeRange(0.5, 1.5)
rows = [np.empty(reader.sample_count(ch, window), dtype=np.float64) for ch in labels]
reader.read_physical(labels, window, out=rows)
assert [len(row) for row in rows] == [14, 32]
```

pyEDFlib 0.1.42 的 [`readsignal` 和 `read_digital_signal`](https://pyedflib.readthedocs.io/en/latest/ref/edfreader.html) 也能写入预分配的数组。注意 `readsignal` 的小写 `s`。用同一组物理值缓冲区时，分别调用 `reader.readsignal(1, 7, 14, rows[0])` 和 `reader.readsignal(0, 16, 32, rows[1])`。

### 在同一时间轴上分析

MNE-Python 1.13.2 的 [`Raw` 使用统一采样率](https://mne.tools/stable/generated/mne.io.read_raw_edf.html)。将两个通道一起载入时，14 Hz 通道会上采样到 32 Hz。此时 `raw.get_data(start=16, stop=48)` 的形状为 `(2, 32)`。若需逐点核对原始数据，可按采样率分别打开文件。EEG 通道的 [`get_data()` 默认单位为 V](https://mne.tools/stable/documentation/implementation.html)，和文件单位为 `uV` 的通道比较前要换算单位。

## 读取单个通道

读取已打开文件的整路原始数字码时，三者均直接返回 NumPy 数组。以该文件的首个通道 `channel0` 为例：

| 任务 | fastbdf | edfio | pyEDFlib |
|---|---|---|---|
| 读完整数字码 | `reader.read_digital("channel0")` | `edf.get_signal("channel0").digital` | `reader.readSignal(0, digital=True)` |
| 从样本 16 开始读 32 个物理值 | `reader.read_physical("channel0", fastbdf.SampleRange(16, 48))` | `edf.get_signal("channel0").get_data_slice(0.5, 1.5)`（该通道为 32 Hz） | `reader.readSignal(0, start=16, n=32)` |

## 如何解读覆盖范围

- edfio 提供独立的 Python/NumPy 实现，其文档注明会将不连续记录视为连续。本表只覆盖连续文件。fastbdf 的间断时间窗由单独的原生测试验证。[edfio 格式支持与限制](https://edfio.readthedocs.io/en/stable/)
- pyEDFlib 基于 EDFlib，这组对照覆盖 Python 接口、NumPy 输出及其写出的文件。项目另以 C API 直接验证 EDFlib 1.27。[pyEDFlib 项目说明](https://pyedflib.readthedocs.io/en/latest/) · [EDFlib 逐项对照](edflib-1.27.md)
- [项目基准中的 MNE 适配器](../benchmarks/library_reads.py) 按采样率分组打开文件，保留每个通道的原始采样点，再将单位换回文件标定单位。[公开数据集结果](https://blog.miyan.site/fastbdf/benchmarks/?lang=zh&dataset=sleep-edf)
