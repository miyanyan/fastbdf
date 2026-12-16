# Writer 写入性能

[跨库基准](../benchmarks/comparison/README.md)比较不同库从创建文件到完成写入的总耗时。下面的独立实验拆分写入阶段，便于观察合批大小、注释密度和文件收尾的影响。

## 复现当前 Writer

使用基准测试预设构建，选择一个负载运行。省略输出目录时程序创建临时文件，验证后自动清理。可选的第二个参数指定要新建的目录，便于保留文件或选择测试卷。每次运行输出一行 CSV 数据，包含文件大小、记录数、事件数和各阶段耗时。

```sh
pixi run --locked build-bench
```

Windows 多配置构建可以运行

```powershell
build/bench/benchmarks/Release/fastbdf_writer_bench.exe bdf-packed-long
build/bench/benchmarks/Release/fastbdf_writer_bench.exe bdf-packed-long --batch-records=32
build/bench/benchmarks/Release/fastbdf_writer_bench.exe plus-dense4 writer-output
```

Linux 单配置构建可以运行

```sh
build/bench/benchmarks/fastbdf_writer_bench plus-sparse
build/bench/benchmarks/fastbdf_writer_bench bdfplus-packed --batch-records=5
```

预编码 BDF 的五条一批使用 `bdf-packed-long-five`，其逐条对照为 `bdf-packed-long`。BDF+ 的对应负载为 `bdfplus-packed-five` 和 `bdfplus-packed`。直接运行 `fastbdf_writer_bench` 可以列出全部负载名。

给预编码负载传入 `--batch-records=N` 可以复测其他批大小。即使 N 为 1，指定该参数时也会使用 `write_packed_records()`。CSV 的 `records_per_call` 列记录选定的批大小，最后一批按剩余记录数提交。
