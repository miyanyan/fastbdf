# EDF/BDF 跨库对照

## 文件互读

下表的每个单元格包含两个实际写入方向。一个方向由 fastbdf 的 C++ Writer 生成文件，交给对应 Python 库读取；另一个方向由该库从数字样本新建文件，交给 fastbdf Reader 读取。

| 对照库（锁定环境） | EDF | BDF | EDF+C | BDF+C |
|---|---|---|---|---|
| edfio 0.4.18 | 双向 | 双向 | 双向 | 双向 |
| pyEDFlib 0.1.42 | 双向 | 双向 | 双向 | 双向 |

每个文件包含四条 0.5 秒记录，两个通道分别以 32 Hz 和 14 Hz 采样，物理单位为 µV（文件中写作 `uV`）和 V。波形包含 16 位或 24 位数字范围的两个端点及随记录变化的中间值。数字码逐点精确比较，物理值按标定公式独立计算，以 `rtol=2e-12, atol=1e-13` 在文件单位下比较。Plus 文件另核对两条事件的起点、UTF-8 描述、显式持续时间和缺失持续时间。

```sh
pixi run --locked -e mne test-binding
```

`python_interop` 是其中的跨库 CTest 用例。它使用临时生成的文件，覆盖随 PR 运行的 Windows 和 Linux 测试。

## 如何解读覆盖范围

- edfio 提供独立的 Python/NumPy 实现，其文档注明会将不连续记录视为连续。本表只覆盖连续文件。fastbdf 的间断时间窗由单独的原生测试验证。[edfio 格式支持与限制](https://edfio.readthedocs.io/en/stable/)
- pyEDFlib 基于 EDFlib，这组对照覆盖 Python 接口、NumPy 输出及其写出的文件。项目另以 C API 直接验证 EDFlib 1.27。[pyEDFlib 项目说明](https://pyedflib.readthedocs.io/en/latest/) · [EDFlib 逐项对照](edflib-1.27.md)
- MNE-Python 的对照面向 EEG 分析，基准统一到伏特。上表保留各通道的原始采样网格和单位。[MNE 对照与实测](python-benchmark.md)
