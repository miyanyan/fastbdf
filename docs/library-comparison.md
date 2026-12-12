# EDF/BDF 跨库对照

最新的[跨库基准报告](benchmark-2026-12-08.md)列出了默认 Reader、显式内存映射和第三方库在相同输入上的耗时，并附有两轮独立观测。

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

## 历史实测：经典 EDF/BDF 波形读取

下表保留早期经典格式的测量。2026-12-02 的[新一轮对照](benchmark-2026-12-02.md)加入带事件的 EDF+C、BDF+C，重测了两份公开录制，并保留了各次计时、文件指纹和四分位数。

三端读取相同的经典 EDF/BDF 文件，使用全部通道、原始采样率和通道头部的单位。首屏返回 `[0 s, 10 s)` 的各通道 float64 数组，全量返回整段记录；计时包含打开、解码、输出分配和关闭。随机短读保持读者打开，在同一组通道及样本下标读取 64 个数字码，三端都返回独立的 int32 数组。

| 输入 | 工作负载 | fastbdf | edfio | pyEDFlib |
|---|---|---:|---:|---:|
| 合成 EDF | 首屏 / ms | 0.36 | 1.10 | 2.81 |
| | 全量 / ms | 2.22 | 2.96 | 33.13 |
| | 短读 P95 / µs | 11.5 | 19.6 | 20.0 |
| 合成 BDF | 首屏 / ms | 0.45 | 6.96 | 3.65 |
| | 全量 / ms | 3.28 | 9.49 | 41.85 |
| | 短读 P95 / µs | 17.1 | 13.8 | 22.6 |
| Sleep-EDF PSG | 首屏 / ms | 0.16 | 0.96 | 0.28 |
| | 全量 / ms | 58.39 | 76.43 | 916.55 |
| | 短读 P95 / µs | 22.5 | 32.4 | 32.3 |
| BioSemi BDF | 首屏 / ms | 2.80 | 145.17 | 32.04 |
| | 全量 / ms | 65.59 | 193.85 | 1,052.07 |
| | 短读 P95 / µs | 20.8 | 38.0 | 45.0 |

测量环境为 Windows 11 x64、Ryzen 7 9700X、MSVC Release、Python 3.12.16、NumPy 2.5.5 和 fastbdf 0.1.0。先读取文件计算 SHA-256，再为每种负载预热一轮。三种实现轮换顺序，首屏和全量取 6 轮中位数，随机短读取固定种子生成的 200 个请求的 P95。每次都在计时外逐点比较输出，数字码须完全相等；物理值允许双精度换算误差。CI 运行短版以核对输出。

edfio 的 EDF 接口可选延迟加载，本次首屏和随机短读用延迟模式，全量用预载模式。其 BDF 接口在打开时解码整份文件，保持打开后的短读可从内存取数。在合成 BDF 上，edfio 的短读 P95 最低；如果应用每次翻页都重新打开文件，还应计入首屏一行体现的成本。[edfio 读取 API](https://edfio.readthedocs.io/en/stable/reference.html)

### 输入与复现

历史测量使用一对 120 秒、16 通道的经典格式文件，两个格式使用同一组数字波形生成公式，通道采样率分别为 128.25、256、512 和 1,024 Hz，记录时长 4 秒。当前脚本也生成相同波形的两份连续 Plus 文件。额外的经典格式文件通过 `--file` 指定。JSON 记录文件指纹、库版本、每次计时及汇总值，计时单位均为毫秒。

```sh
pixi run --locked -e mne bench-libraries --json synthetic-results.json
pixi run --locked -e mne bench-libraries --file SC4001E0-PSG.edf --file sub-001_task-26ByBiosemi_eeg.bdf --json library-results.json
```

- Sleep-EDF Expanded 的 SC4001E0-PSG 包含 7 个通道、24,168,000 个样本，SHA-256 为 `2b40a18adf76af69a42d6db1f30f31d26b369f6d27ca0050ef30147ef892b131`。[PhysioNet 文件](https://physionet.org/files/sleep-edfx/1.0.0/sleep-cassette/SC4001E0-PSG.edf)
- OpenNeuro ds005284 的 sub-001 BDF 包含 65 个通道、21,831,680 个样本，本次也读取 Status 通道。SHA-256 为 `a3dcbdc69c5cd2b47c19cd2fcbe27ddbca0baa3deca6881b37e8e02fed970cda`。[数据集及作者](https://doi.org/10.18112/openneuro.ds005284.v1.0.0) · [BDF 文件](https://s3.amazonaws.com/openneuro.org/ds005284/sub-001/eeg/sub-001_task-26ByBiosemi_eeg.bdf)

## 按名称提取混合采样率的片段

假设已经打开上面的双通道文件，需要依次取得 `channel1` 和 `channel0` 在第 0.5 到 1.5 秒的波形。两个端点都落在原始采样时刻。下面的三个接口均能保留两个通道各自的 14 和 32 个物理样本。

| 已打开的读取器 | 调用方式 |
|---|---|
| fastbdf | `reader.read_physical_window(labels, start_s=0.5, stop_s=1.5, as_list=True)`，一次提交有序的通道名和时间窗。 |
| edfio | `[edf.get_signal(name).get_data_slice(0.5, 1.5) for name in labels]`，按名称取各通道后分别切片。 |
| pyEDFlib | 从 `reader.getSignalLabels()` 确定通道索引，再按各自采样率把窗口换算为样本。此例分别调用 `reader.readSignal(1, start=7, n=14)` 和 `reader.readSignal(0, start=16, n=32)`。 |

其中 `labels = ["channel1", "channel0"]`。fastbdf 和 edfio 都要求文件中的目标标签唯一。文件有重名时，fastbdf 的索引接口可以单独选中其中任意一个通道。

## 读取单个通道

读取已打开文件的整路原始数字码时，三者均直接返回 NumPy 数组。以该文件的首个通道 `channel0` 为例：

| 任务 | fastbdf | edfio | pyEDFlib |
|---|---|---|---|
| 读完整数字码 | `reader.read_digital("channel0")` | `edf.get_signal("channel0").digital` | `reader.readSignal(0, digital=True)` |
| 从样本 16 开始读 32 个物理值 | `reader.read_physical("channel0", start=16, count=32)` | `edf.get_signal("channel0").get_data_slice(0.5, 1.5)`（该通道为 32 Hz） | `reader.readSignal(0, start=16, n=32)` |

## 如何解读覆盖范围

- edfio 提供独立的 Python/NumPy 实现，其文档注明会将不连续记录视为连续。本表只覆盖连续文件。fastbdf 的间断时间窗由单独的原生测试验证。[edfio 格式支持与限制](https://edfio.readthedocs.io/en/stable/)
- pyEDFlib 基于 EDFlib，这组对照覆盖 Python 接口、NumPy 输出及其写出的文件。项目另以 C API 直接验证 EDFlib 1.27。[pyEDFlib 项目说明](https://pyedflib.readthedocs.io/en/latest/) · [EDFlib 逐项对照](edflib-1.27.md)
- MNE-Python 的对照面向 EEG 分析，基准统一到伏特。上表保留各通道的原始采样网格和单位。[MNE 对照与实测](python-benchmark.md)
