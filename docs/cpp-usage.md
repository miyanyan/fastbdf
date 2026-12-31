# C++ 读写与格式细节

## 读取整份录制

省略时间窗可读取全部原生采样点。无须根据记录数计算结束时间。即使文件含采集中断，也会读到最后一条记录，间断处不补零。省略通道列表时按文件顺序读取全部波形通道，注释仍通过 `annotations()` 获取。

```cpp
fastbdf::Reader reader("night.bdf");
std::vector<std::vector<float>> rows;
reader.read_physical(rows);
reader.read_physical(reader.select({"Fp1", "Fp2"}), rows);

std::vector<std::int32_t> codes;
reader.read_digital(reader.select("Status"), codes);
```

`read_physical` 与 `read_digital` 都支持单通道、指定通道和全部波形通道。各行长度由 `sample_count(id)` 决定。使用固定存储时每行长度须精确匹配，矩阵要求所有通道采样率相同。

## 按采样点或时间范围读取

`TimeRange` 按时间选取样本，`SampleRange` 按每个通道从 0 开始的原生样本下标选取。两者均包含起点、不含终点，可用于单通道、指定通道和全部通道。采样率不同时，相同下标可能对应不同的时间。

```cpp
std::vector<std::vector<std::int32_t>> digital;
reader.read_digital(fastbdf::SampleRange{100, 200}, digital);
reader.read_digital(reader.select({"Fp1", "Fp2"}), fastbdf::SampleRange{100}, digital);
```

`SampleRange{start, stop}` 将终点截到各通道末尾，省略 `stop` 时读到末尾。起点等于样本总数时返回空结果，超过总数或终点早于起点时抛出 `fastbdf::Error`。用 `reader.sample_count(id, range)` 查询所需长度。需要按缓冲区容量短读时，使用 `read_digital_at` 或 `read_physical_at`。

`reader.read_physical(channel, window, out)` 和 `reader.read_digital(channel, window, out)` 按相对于记录起点的左闭右开时间窗读取。`reader.select("Fp1")` 返回该标签在 `signals()` 中从 0 开始的波形通道索引，跳过注释通道。`reader.select({"Fp1", "Temp"})` 返回一组索引，保留请求顺序和重复项。标签缺失或重名会抛出 `fastbdf::Error`，可直接按索引选择重名通道。传入 `std::vector` 时自动调整长度，传入数组或 `std::span` 时长度必须等于 `reader.sample_count(channel, window)`。

```cpp
#include <chrono>
#include <cstdint>
#include <vector>

#include <fastbdf/fastbdf.hpp>
using namespace std::chrono_literals;

fastbdf::Reader reader("night.bdf");
auto channel = reader.select("Fp1");
fastbdf::TimeRange window{30s, 40s};
std::vector<float> samples;
reader.read_physical(channel, window, samples);
const auto& unit = reader.signals()[channel].unit;

std::vector<std::int32_t> codes;
reader.read_digital(channel, window, codes);
```

`read_physical` 将标定后的物理值写入 `float` 或 `double` 缓冲区。单位由每个通道的文件头字段 `unit` 指定。Reader 不会将 `mV` 换算为 `uV`，空字段表示单位未知。

`read_digital` 返回按文件头数字范围限幅的数字码。所有格式都可以用 `std::int32_t` 接收。EDF 和 EDF+ 的 `read_digital`、`read_digital_at` 和 `Cursor::read_digital` 还支持 `std::int16_t`，每个样本占 2 字节。BDF 和 BDF+ 的数字码为 24 位，即使标定范围较窄或请求为空，传入 `std::int16_t` 也会抛出 `fastbdf::Error`，保持输出和游标位置不变。

窗口会跳过采集间断，在文件尾截短。样本数量无法证明时间连续。需要恢复实际时间时，先用 `sample_index_at_or_after(channel, window.begin)` 找到首个样本下标，再用 `sample_time` 查询各点时间。按样本下标读取并允许短读时，使用 `read_physical_at` 或 `read_digital_at`。

## 在 UWP 应用中打开文件

从 Windows 10 版本 1803 起，UWP 应用可以用 `Reader` 打开应用有权访问的本地文件。请传入完整路径，例如应用的 `LocalFolder` 中的文件路径。UWP 构建使用 [`CreateFileFromAppW`](https://learn.microsoft.com/windows/win32/api/fileapifromapp/nf-fileapifromapp-createfilefromappw)，Windows 桌面应用仍使用 `CreateFileW`。两种构建都支持按偏移读取和只读内存映射。

## 读取混合采样率的波形

`Reader(path)` 默认使用 `FileAccess::positional`，始终按文件偏移读取。反复读取已录完文件中的短片段时，可使用 `fastbdf::Reader reader(path, {.access = fastbdf::FileAccess::mapped});`。第二个参数是 `fastbdf::ReaderOptions`。`access` 选择文件访问方式，`annotations` 控制注释的加载时机，默认使用 `AnnotationMode::lazy`。映射模式在构造时建立只读内存映射，若失败会抛出异常。读取波形时从经过边界检查的映射区直接解码到输出，无需先复制原始字节。输出由调用方持有，在 Reader 销毁后仍然有效。请在 Reader 存续期间保持文件内容和长度不变。

`ReaderOptions::record_count_policy` 控制记录数校验。默认的 `strict` 要求文件在完整记录边界结束，且完整记录数与文件头声明值一致。声明为 `-1` 表示数量未知，此时按文件长度推算。

`fastbdf::Reader file(path, {.record_count_policy = fastbdf::RecordCountPolicy::infer});` 按文件长度读取全部完整记录，即使其数量多于或少于声明值。`file.declared_record_count()` 保留头部原值，`file.record_count()` 返回实际可读条数，`file.ignored_tail_bytes()` 返回跳过的末尾字节数（末尾对齐时为零）。两个策略都只读源文件，使用相同的文件头和注释解析规则。

对于仍在追加的连续 EDF/BDF 文件，请使用普通偏移读取。写端调用 `writer.flush()` 后，已打开的读端可调用 `reader.refresh()`，返回本次新增的完整记录数（无新增时为 0）。`record_count()`、`sample_count()` 和时间范围随之更新；不足一条记录的末尾字节不计入可读范围，`ignored_tail_bytes()` 报告其长度。在文件可能已存在半条记录时，使用 `RecordCountPolicy::infer` 打开；默认的严格打开策略不变。

```cpp
fastbdf::Reader reader(path, {.record_count_policy = fastbdf::RecordCountPolicy::infer});
// 采集端独立追加完整记录并调用 writer.flush()。
const auto first = reader.sample_count(0);
if (reader.refresh()) {
    std::vector<std::int32_t> samples;
    reader.read_digital(0, fastbdf::SampleRange{first, reader.sample_count(0)}, samples);
}
```

`refresh()` 使用已打开的文件句柄，不重新打开路径。不支持内存映射、非连续文件或文件截断；文件头的通道布局不得变化。首条 Plus 记录出现时会补充实际起始时间的小数秒部分。软件注释的记录范围和文件头声明的记录数仍以打开时为准（需要新信息时重新打开 Reader）。不得在同一 Reader 或其 Cursor 正在进行其他操作时调用 `refresh()`。

```cpp
#include <chrono>
#include <vector>

#include <fastbdf/fastbdf.hpp>
using namespace std::chrono_literals;

fastbdf::Reader file("night.bdf");
auto ids = file.select({"Fp1", "Temp"});
std::vector<std::vector<double>> values;
file.read_physical(ids, {30s, 40s}, values);
// 处理完当前窗口后，下一页可以复用相同的行缓冲区。
file.read_physical(ids, {40s, 50s}, values);
```

`values[i]` 对应 `ids[i]`，各通道保留自己的样本数。时间相对于实际记录起点，窗口包含起点并排除终点。窗口跨过文件尾时只写入剩余样本，完全在文件尾之后时各行为空。通道 ID 从 0 开始，仅计入普通信号。标签有重名时可以遍历 `signals()` 选择 ID。

多通道读取沿用 `read_physical(ids, range, out)` 和 `read_digital(ids, range, out)`。各行保留各自通道的单位或数字码范围。单精度物理值先用双精度标定。

二维 vector 会自动调整行数和行长。也可以用 `std::span<const std::span<T>>` 借用已有的各行存储。每行长度须为 `file.sample_count(id, range)`，不同输出行的样本存储不得重叠。重复请求同一通道时也须提供独立的输出行。Reader 在写入样本前检查所有行，长度不符或存储重叠时抛出 `fastbdf::Error`。

例如，已知连续一秒内 Fp1 有 256 个样本、Temp 有 1 个样本，可以直接填充两个数组，首次读取就省去清零。

```cpp
#include <array>
#include <span>

std::array<double, 256> fp1;
std::array<double, 1> temp;
std::array<std::span<double>, 2> rows{fp1, temp};
file.read_physical(ids, {0s, 1s}, rows);
```

`file.signals()` 按文件顺序列出波形通道，`file.signals()[id].label` 就是该 ID 的标签。跨多条记录读取少数通道时，优先按 ID 升序请求物理相邻的通道。例如，显示顺序为 `[3, 2, 1, 0]` 时，可以按 `[0, 1, 2, 3]` 读取，再反向遍历结果。EDF+/BDF+ 的注释通道不占波形 ID，所以相邻 ID 在文件中也可能隔着注释区。

EDF 和 BDF 共用编译期 SIMD 开关。x86-64 默认使用 SSE2。EDF 在 16 位通道中限幅，输出为 `std::int16_t` 时省去扩展步骤，BDF 先解包 24 位样本再限幅。AVX2 编译目标还能每次标定四个双精度物理量。对于 BDF，目标支持 SSSE3 时可用字节重排指令解包，例如 GCC 或 Clang 的 `-mssse3`。支持 `/arch:SSE4.2` 的 MSVC 可用该选项启用字节重排。部署机器须支持构建时指定的目标。其他架构使用普通 C++ 实现。要关闭显式 SIMD，可在配置 fastbdf 时设置 CMake 选项 `-DFASTBDF_USE_SIMD=OFF`，或在直接使用头文件时定义 `FASTBDF_USE_SIMD=0`。由于 fastbdf 是纯头文件库，同一程序中包含它的翻译单元应使用一致的 SIMD 设置和目标指令集。

对于已有的样本，`file.sample_time(id, index)` 返回相对于第一条记录的精确采样时间，包含记录间断。结果由 `std::chrono::nanoseconds` 类型的 `whole_nanoseconds` 和额外的 `numerator / denominator` 纳秒组成。例如，1 秒记录内有 3 个样本时，下标 1 对应 333,333,333 个整纳秒加 1/3 纳秒。

```cpp
std::array<std::int32_t, 4096> chunk;
auto cursor = file.cursor(ids[0]);
cursor.seek(-512, std::ios_base::end);  // 该通道至少有 512 个样本
auto n = cursor.read_digital(chunk);    // 只使用 chunk 的前 n 个元素
```

`file.read_digital_at(id, first, out)` 和 `file.read_physical_at(id, first, out)` 支持按绝对样本下标并发读取。顺序读取用 `cursor.read_digital(out)` 或 `cursor.read_physical(out)`。`out` 可以是可写数组、`std::vector` 或 `std::span`。这四个方法均标有 `[[nodiscard]]`，返回实际读取的样本数。短读时只使用返回数量对应的前缀，尾部保留原值。每个 `Cursor` 独立维护位置，支持 `seek/tell/rewind`。游标借用 Reader，须在 Reader 移动或销毁前结束使用。多个游标可以独立读取同一通道。

## 读取到矩阵

`MatrixView<T>` 借用调用方的存储，以 `(通道, 样本)` 为逻辑坐标。矩阵行数须等于请求的通道数，列数须等于窗口内每个通道的实际样本数。数字码使用 `std::int32_t`（EDF 和 EDF+ 也可使用 `std::int16_t`），物理值使用 `float` 或 `double`。下面从两个 512 Hz 的通道读取连续一秒，结果按采样点交错排列。

```cpp
std::array<double, 2 * 512> buffer;
auto ids = file.select({"Fp1", "Fp2"});
auto view = fastbdf::MatrixView<double>::column_major(buffer, 2, 512);
file.read_physical(ids, {0s, 1s}, view);
// buffer[0]、buffer[1] 分别是 Fp1、Fp2 的第一个样本。
```

| 构造方式 | 元素 `(c, s)` 的位置 |
| --- | --- |
| `row_major(buffer, channels, samples)` | `buffer[c * samples + s]` |
| `column_major(buffer, channels, samples)` | `buffer[s * channels + c]` |
| `strided(buffer, channels, samples, strides)` | `buffer[c * strides.channel + s * strides.sample]` |

要写入子矩阵，传入从其首元素开始的 `std::span`，并保留原矩阵的步长。下面从下标 4 开始写入两行，每行 100 点，两个行首相距 512 个元素。

```cpp
auto padded = fastbdf::MatrixView<double>::strided(
    std::span(buffer).subspan(4), 2, 100, fastbdf::MatrixStrides{.channel = 512, .sample = 1});
```

`channel` 和 `sample` 分别表示相邻通道和相邻采样点之间的元素数，省略的字段默认为 1。也可按顺序传入两个步长，例如 `strided(std::span(buffer).subspan(4), 2, 100, 512, 1)`。步长须为非负值，所有实际元素必须在存储范围内且彼此互不重叠。视图可以复用，底层存储须在读取期间有效。

已有按「通道 × 样本」排列的 Eigen 矩阵时，把整块存储 `std::span(matrix.data(), matrix.size())` 传入相应工厂即可。默认的 `Eigen::MatrixXd` 使用 `column_major`，显式指定 `Eigen::RowMajor` 时使用 `row_major`。

构造视图时检查布局，读取时先核对所有通道的样本数，形状不匹配会在写入前抛出 `fastbdf::Error`。窗口跨过文件末尾或采集中断时，以实际存在的样本为准。矩阵的所有通道必须具有相同采样率。混合采样率请使用逐通道 vector 或 span，即使窗口为空或行长恰好相等也一样。

## 一次写入完整录制

数据已全部在内存中，且各通道长度和采样率相同时，可以调用 `fastbdf::write(path, data, sample_rate_hz, metadata)`。下面将两个 4 Hz 通道写入 EDF+，在录制开始后 250 毫秒添加注释。

```cpp
#include <chrono>

#include <fastbdf/writer.hpp>

int main()
{
    using namespace std::chrono_literals;
    const double data[][4] = {{0.5, 1.0, -0.5, 0.0}, {1.0, 2.0, 3.0, 4.0}};
    fastbdf::write("pair.edf", data, 4,
                   {.labels = {"Fp1", "Fp2"}, .unit = "uV", .annotations = {{250ms, {}, "start"}}});
}
```

单通道可以直接传入一维数组、`std::vector` 或 `std::span`。多通道按文件顺序传入连续存储的行容器，每行的样本也要连续，例如 `std::vector<std::vector<float>>` 或 `std::vector<std::span<const double>>`。每行至少有一个样本，所有通道的样本类型相同。

- `std::int16_t` 和 `std::int32_t` 表示数字码，每个码值对应一个物理单位，超出格式范围会报错。`float` 和 `double` 表示有限的物理值，写入时逐通道选择量程并量化。
- `fastbdf::WriteMetadata` 提供整次录制的元数据，可以省略。默认标签是 `Ch1`、`Ch2` 等，单位为空，起始时间为当前 UTC 时间。`.edf` 和 `.bdf` 分别选择 EDF+ 和 BDF+。显式指定的 `format` 优先，普通 EDF 和 BDF 不支持注释。
- 记录时长沿用 `Writer` 的默认值。整数采样率使用一秒记录，2.5 Hz 使用两秒记录。每个通道须提供整条记录的样本数。例如 8 Hz 下可以写入 16 点，12 点则需用 `Writer` 显式指定 500 ms 等合适的记录时长。
- `annotations` 是相对 `start` 的 `fastbdf::Annotation` 列表。Plus 格式每条记录有一个 120 字节的注释通道，包含计时信息。样本不足整条记录或注释放不下时，函数在打开文件前抛出 `fastbdf::Error`。
- 函数创建或覆盖目标文件，返回前会调用 `close()`。I/O 失败可能留下部分文件。需要更大的注释容量、分批写入、混合采样率或自定义各通道量程时，请使用 `Writer`。

## 写入并补记注释

每个 `Writer` 实例从创建到销毁均由同一个线程顺序操作，包括写样本、登记注释、调用 `flush()` 和 `close()`。不同线程可以各自使用独立的 Writer 写不同文件。

```cpp
#include <array>

#include <fastbdf/fastbdf.hpp>
using namespace std::chrono_literals;

fastbdf::RecordingInfo info{.format = fastbdf::Format::bdf_plus};
info.add_signal({.label = "Fp1", .unit = "uV", .physical_range = {-100, 100}, .sample_rate_hz = 4});
info.add_signal({.label = "Temp", .unit = "C", .sample_rate_hz = 1});

auto writer = fastbdf::Writer::create("new.bdf", info);
writer.write_digital_record(std::array<std::int32_t, 5>{-200, 0, 200, 400, 20});
writer.add_annotation({250ms, std::nullopt, "stimulus"});
writer.close();
```

写入时只需用 `sample_rate_hz` 指定每个通道的采样率。原先以每记录样本数配置的通道，按「每记录样本数 ÷ 记录时长（秒）」换算。例如原来每 500 ms 写 128 点，现在填写 256 Hz。

`RecordingInfo::record_duration` 是 `std::chrono::nanoseconds`，默认值为 `fastbdf::auto_record_duration`。Writer 在创建时选择所有通道都能写入整数个样本的最短整数秒时长。

自动模式将各采样率表示为分数，以分母的最小公倍数作为记录的秒数。允许的采样率误差小于 `1e-12 Hz`。例如，`2.5000000000002 Hz` 会按 `2.5 Hz` 写入。`writer.info().signals[i].sample_rate_hz` 显示实际使用的值，传入的 `RecordingInfo` 保持不变。

文件头最多容纳 9,999 个通道（含注释），每通道每条记录最多 99,999,999 个样本。Writer 按完整记录分配缓冲区，大记录可能需要更多内存。EDFlib 等读取器可能拒绝过大的记录或过多的通道。若需符合 [EDF+ 的 61,440 字节上限](https://www.edfplus.info/specs/guidelines.html)，请将注释空间计入记录大小。例如 64 个 1000 Hz 通道默认使用 1 秒，显式指定 250 ms 后每条波形数据占 32,000 字节。

显式指定时长时，Writer 直接校验原始采样率。例如 2.5 Hz 和 1 Hz 的通道会自动选择 2 秒，每条分别写入 5 点和 2 点。显式设置 `info.record_duration = 1s` 时，2.5 Hz 无法得到整数个样本，`Writer::create` 会在打开目标文件前抛出 `fastbdf::Error`。只有纯注释文件可指定 `0ns`。

`writer.info()` 和 `reader.header()` 都返回 `const fastbdf::RecordingInfo&`，通道类型统一为 `SignalSpec`。新建通道的 `samples_per_record` 默认为 0，仅用于查看结果。通过 `writer.info().record_duration` 和 `writer.info().signals[i].samples_per_record` 获取实际布局，原始配置保持不变。

可以直接将 `reader.header()` 传给 `Writer::create` 复用文件配置。要调整时长，先用 `auto info = reader.header();` 复制配置，再修改 `info.record_duration`。创建 Writer 时始终根据采样率和最终时长重新计算样本数，忽略传入的 `samples_per_record`。

`create` 会覆盖目标路径。`info.start` 是一个纳秒精度的时间点，默认取 `system_clock::now()`。EDF+/BDF+ 将整秒写入文件头，将小数秒写入第一条记录的计时标注。普通 EDF/BDF 只保存整秒。省略 `digital_range` 时，`Writer::create` 按最终格式选取完整的 16 位或 24 位数字范围。通道也可以显式指定较窄的标定，例如 `.digital_range = fastbdf::DigitalRange{-32768, 32767}`。创建后可通过 `writer.info().signals` 查看实际采用的范围。整记录写入使用 `write_digital_record(samples)` 或 `write_physical_record(samples)`，样本按文件通道顺序连续排列。设备已输出小端样本时，`write_packed_record` 可直接接收普通通道字节，注释通道由库插入。

默认策略 `fastbdf::NonFinitePolicy::reject` 会在编码前检查浮点样本。遇到 NaN 或无穷值时，Writer 抛出异常，本次调用的样本均不会写入。

若采集时需要继续写入，可用 `fastbdf::Writer::create(path, info, {.non_finite = fastbdf::NonFinitePolicy::clamp})`。该策略跳过预扫描，将 NaN 和负无穷映射到物理量程下限，正无穷映射到上限。读回时无法区分替换值与真实的饱和样本。若设备用 NaN 表示缺失，请另行记录缺失区间。

设备一次提供多条预编码记录时，调用 `write_packed_records(std::span<const std::byte>)`。按时间顺序拼接完整记录，每条内部按文件通道顺序排列，仅传入波形通道。每条的字节数等于所有波形通道的 `samples_per_record` 之和乘以 2（EDF）或 3（BDF）。例如 16 通道、每条每通道 256 点的 BDF，每条占 12 KiB。当 `buffer` 的前 60 KiB 已填入 5 条记录时，可以一次提交这段数据。

```cpp
writer.write_packed_records(std::span{buffer}.first(5 * 16 * 256 * 3));
```

由调用者决定一批攒几条以及何时提交。Writer 在调用返回前将本批交给底层流，此后可立即复用输入。空批次写入零条，末尾有残缺记录时整批报错。逐通道写到一半时需先补齐当前记录。

逐通道写入使用 `write_digital(samples)` 或 `write_physical(samples)`，也可以用 `write_digital(channel, samples)` 或 `write_physical(channel, samples)` 显式核对通道顺序。每次传入该通道一条记录的样本。两种写入方式都支持 C 数组、`std::array`、`std::vector` 和 `std::span` 等连续范围。`std::int16_t` 和 `std::int32_t` 按数字码写入，`float` 和 `double` 按物理值标定，换算使用双精度。

批量写入使用 `write_digital(channels)` 或 `write_physical(channels)`。按文件顺序为每个波形通道提供一段连续样本，各通道的采样率可以不同，但必须对应相同数量的完整记录。同类型通道可以直接传入 `std::vector<std::vector<float>>` 或 `std::vector<std::span<const double>>`。同时写入物理值和数字码时，用 `write_mixed(channels)` 传入 `std::vector<fastbdf::Writer::SignalSamples>`，每个通道按自己的元素类型编码。例如上面的 Fp1 和 Temp 通道可以一次写入两条记录。

```cpp
const std::vector<std::vector<std::int32_t>> channels{
    {-200, 0, 200, 400, -100, 0, 100, 200},
    {20, 21},
};
writer.write_digital(channels);
```

`add_annotation()` 按添加顺序将注释写入已有完整记录的注释区。空间不足时，注释排队等候，随后续完整记录一起写入。

`flush()` 刷新完整记录及注释，保留尚未写完的波形记录。若仍有注释排队，`flush()` 会抛出 `fastbdf::Error` 并保留这些注释。若只是缺少记录，可补写波形后重试。刷新成功后，暂停写入并重新打开 `Reader` 即可读取注释。文件头记录数仍为 `-1`，直到 `close()` 检查最后一条记录和待写注释、回填记录数并关闭文件。关闭成功后可以重复调用。

已配置波形通道但没有写入样本或注释时，`close()` 只保留文件头，记录数为 0。没有首条记录存放秒内时间，起始时间只能保留到整秒。若已有待写入的注释，需要先写入至少一条完整的波形记录。

纯注释 EDF+ 和 BDF+ 文件的记录时长默认为 `0ns`。添加注释时 Writer 会按需生成记录。没有注释时，关闭空文件会生成一条计时记录。

Writer 析构时会尝试调用 `close()`，即使正在因异常展开栈也会尝试收尾。析构函数不会抛出异常。若最后一条记录只写了部分通道，收尾仍会失败。要确认收尾成功，请显式调用 `close()` 并处理异常。`is_open()` 仅表示文件是否仍打开。

EDF+ 和 BDF+ 默认每条记录预留一个 120 字节的注释通道。需要更多空间时，在创建 Writer 前调大 `WriterOptions::annotation_bytes_per_signal`，例如设为 240。EDF+ 取 2 的倍数，BDF+ 取 3 的倍数。

## 文件头匿名化

```cpp
#include <fastbdf/anonymize.hpp>

void make_copy()
{
    fastbdf::anonymize("input.bdf", "copy.bdf");
}
```

`anonymize` 只创建新文件，目标已存在时会报错。若要直接修改原文件，先关闭所有读写器，再调用 `fastbdf::anonymize_in_place("input.bdf")`。原地修改只写入 176 字节，无需扫描波形。写入中断可能导致文件头只更新一部分。

两种方式均校验文件头和记录数，清除患者信息及录制信息，将开始时间的整秒部分设为 `2000-01-01 00:00:00`。Plus 文件保留亚秒偏移。波形、注释和采集中断均逐字节保留，适用于 EDF、BDF 及其连续和不连续 Plus 格式。分享前请另行检查通道标签、其他通道信息和注释文本中是否含有身份信息。

## BDF 的 Status 触发通道

调用 `info.add_signal(fastbdf::SignalSpec::bdf_status(1000))`，在 BDF 或 BDF+ 的波形通道末尾添加 1000 Hz 的 `Status` 通道。使用 `write_digital` 写入有符号 24 位范围内的 `std::int32_t` 样本。BDF+ 文本注释仍通过 `add_annotation` 单独写入。

`read_digital` 保留原始数字值。按 [BioSemi 的约定](https://www.biosemi.com/faq/trigger_signals.htm)，第 0 至 15 位是触发码，第 16 至 23 位是设备状态。样本已扩展为有符号 32 位整数，取系统状态时先屏蔽高位再右移。

```cpp
std::vector<std::int32_t> words;
reader.read_digital(reader.select(fastbdf::bdf_status::label), words);
for (auto word : words) {
    const auto code = word & 0xFFFFu;
    const auto system = (word & 0xFF0000u) >> 16;
    std::cout << code << ' ' << system << '\n';
}
```

## 格式与兼容行为

| 能力 | 行为 |
|---|---|
| 经典 EDF、BDF | 读写 16 位或 24 位小端信号，保留经典 patient 和 recording 字段 |
| 连续 EDF+、BDF+ | 读写结构化元数据、负增益、亚秒起点、混合采样率、UTF-8 注释、多注释通道及仅含注释的文件 |
| 不连续 EDF+D、BDF+D | 可读取有正记录时长的波形，`record_start(r)` 返回考虑间断后的相对时间。时间窗跳过间断，不填充样本。Writer 输出连续记录。零记录时长仅支持纯注释文件 |
| 数值 | digital 输出按头部数字范围截断；physical 依据头部标定转换。physical 写入将物理端点精确映射到对应数字端点，越界值饱和，区间内换算后向零取整。packed 写保留输入字节 |
| 时间与编码 | 时间使用标准 `std::chrono::nanoseconds`，精度为 1 ns。注释缺失时长用 `std::nullopt`，零时长用 `std::chrono::nanoseconds{0}`。注释正文统一使用 `std::string`。调用方负责提供符合 EDF+ 规范的 UTF-8 字节。头部字段由调用方提供可打印 ASCII 字节 |
| 注释读取 | 默认 `lazy` 在首次访问 `annotations()` 时加载。`none` 跳过注释，`all` 在打开时加载全部，`until_recording_ends` 复现 EDFlib 的停止标记规则。延迟加载时，连续记录的首次打开只需读取头部和第一条记录的计时信息；不连续记录要建立时间索引 |
| 错误与文件生命周期 | 捕获 `fastbdf::Error` 并查看 `code()`。应用直接持有 `Reader` 和 `Writer`；读完后释放 Reader，写完后调用 `Writer::close()` |

连续记录的总时长可以超出 `std::chrono::nanoseconds` 的表示范围。按样本下标仍可读取末尾波形；若请求的记录起点超出范围，`record_start(r)` 会抛出 `fastbdf::Error`。时间窗的两个端点及解析的 EDF+/BDF+ 时间戳仍须能用 `std::chrono::nanoseconds` 表示。

EDFlib 的 `*_hr` 注释写函数接收微秒，旧函数接收 100 微秒单位，迁移时使用相应的 `std::chrono::duration` 转换。EDFlib 用户从原生 C++ 接口迁移，本项目不导出其 C ABI。

### 与 EDFlib 1.27 交换文件

上游 50 个公开函数对应的 C++ 用法、已验证行为和待补测试见 [EDFlib 1.27 功能对照表](edflib-1.27.md)。

双向测试覆盖连续 EDF+ 和 BDF+。测试用 EDFlib 生成文件，由 fastbdf 读取实际头部、样本和注释并重新生成文件，最后由 EDFlib 打开并核对。经典 EDF、BDF 可以由 fastbdf 生成后交给 EDFlib 读取；EDFlib 的写接口只生成 Plus 格式。

- 空描述注释保留起点、时长和顺序。每条记录开头专门用于计时的空描述不会计入注释数。
- 注释时间的小数部分保留至纳秒，超过 9 位的小数向零截断。fastbdf 解析完整的 TAL 时间字段，不采用 EDFlib 持续时间的前 15 字符限制；与 EDFlib 交换文件时应注意其时间精度及解析范围。
- 调用方提供 UTF-8 注释正文，fastbdf 保留全文及 TAB、LF、CR。每条带时间戳的注释列表（TAL）须完整放入一条记录的一个注释通道，容量包含时间戳、分隔符和结束字节。首个注释通道还要给记录计时 TAL 留出空间。容量不足时 `flush()` 和 `close()` 都会报错。写入遇到 NUL 提前结束，其余禁止的 ASCII 控制字符替换为句点。读取不校验 UTF-8 编码，但会拒绝正文中禁止的 ASCII 控制字符。
- 交给 EDFlib 1.27 读取时，调用方须将每条正文控制在 512 个 UTF-8 字节以内才能完整读回；若还需用 EDFlib 1.27 的写入接口重新导出，上限为 40 字节。多字节字符按编码后的字节数计算。
- 结构化患者和记录字段中的附加说明保留原有下划线及内部空格。
- fastbdf 可以读取零记录文件，EDFlib 1.27 会拒绝打开这类文件。
