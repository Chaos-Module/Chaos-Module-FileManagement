# Chaos 文件管理

对应旧 Chaos 的 `CH-FILE-001`。当前版本独立加载后读取手环 `/data` 的首批八条文件系统记录，区分目录并将文本预览提供给 Core。等效项的导航、刷新、翻页、文件预览和编辑仍待接入手环页面。

## 构建

需要 Core 的 SDK ABI 2 目录扩展。使用 Core 的构建入口生成目标产物。

```text
python build.py --target p67-3.101.043 --module file_management
python build.py --target n67-3.1.190 --module file_management
```

源码也可以在模块仓库内编译。向 Cargo 提供 Core 的 SDK 路径，例如两个仓库在同一目录时

```text
cargo --config 'patch.crates-io.chaos-sdk.path="../Chaos-Module-Core/sdk"' build --offline --locked --release --target thumbv8m.main-none-eabi
```

Core 的加载实验将目录预览写入 `/data/chaos/p2.result`。激活调用内打开和关闭目录句柄，停用时没有待释放的文件句柄。
