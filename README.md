# Chaos 文件管理

## Cube 功能包

在小米手环 10 Pro `3.101.043` 上通过 Cube 打开文件管理。当前提供 `/data` 及子目录浏览、八项分页、刷新、上一级、返回根目录和文件信息。支持只读预览前 2 KiB UTF-8 文本或前 256 字节 HEX，打开文件信息或预览均不会写入文件。读取目录失败时保留原目录与列表。图片查看、写操作及真机验收待完成。N67 通过 Chaos Core 的精确目标独立编译和 ARM 宿主验证，使用同一业务源码；整机模拟与真机待验。

构建使用 [Cube 文件 SDK](https://github.com/Chaos-Module/Cube/commit/b8dfe5245e5c341c900e280e51daf6eeda08e9e1) 或含该提交的 Cube 版本。此前仅实现目录接口的 Cube 构建可继续浏览目录，使用当前构建可打开文件预览。在 Cube 仓库执行：

```sh
python tools/build.py --firmware /path/to/vela_ap.bin --plugin ../Chaos-Module-FileManagement/cube
```

产物位于 Cube 的 `dist/band10pro-3.101.043/plugins/file_management.cube`。模块源码使用 Apache-2.0，通过 Cube 公开 ABI 调用目录与原生列表。Cube 的入口和工具链由 Cube 仓库提供，沿用其许可和来源声明。

在文件管理仓库可运行模块的主机回归：

```sh
clang -Wall -Wextra -Werror -I ../Cube/sdk/c cube/main.c tests/cube_browser.c -o cube-browser-test
./cube-browser-test
```

## 旧版 Core 探针

对应旧 Chaos 的 `CH-FILE-001`。在支持页面目录读取的 Core 中，启用后从「插件管理 → 文件管理」打开 `/data`。每页显示八个条目并区分文件、目录和其他类型。上一页、下一页使用目录记录偏移，刷新回到第一页。读取失败时保留上次列表，退出页面后清理绘制句柄。旧版 ABI 2 宿主仍可使用目录诊断预览。

当前只浏览 `/data` 的直接条目。进入子目录、文件详情及写入操作、手环上的显示和触控验收待完成。

## 构建

需要 Core 的 SDK ABI 2 与共享 UI 组件库。使用 Core 的构建入口生成目标产物。

```text
python build.py --target p67-3.101.043 --module file_management
python build.py --target n67-3.1.190 --module file_management
```

源码也可以在模块仓库内编译。向 Cargo 提供 Core 的 SDK 路径，例如两个仓库在同一目录时

```text
cargo --config 'patch.crates-io.chaos-sdk.path="../Chaos-Module-Core/sdk"' --config 'patch.crates-io.chaos-ui.path="../Chaos-Module-Core/modules/Chaos-UI-Components"' build --offline --locked --release --target thumbv8m.main-none-eabi
```

Core 的加载实验将目录预览写入 `/data/chaos/p2.result`。激活和页面刷新时使用短期目录句柄，读取结束即关闭。停用清除目录服务与页面借用。


Core支持从本仓`cube/build.toml`发现Cube构建源和目标。主仓使用
`python3 build.py --target p67-3.101.043 --approve-cube all`编译所有兼容官方模块；
`python3 build.py --all --approve-cube all`按各自目标分别编译。无需外部Cube工具仓。
构建要求子仓工作树清洁并匹配主仓gitlink；产物、源提交和排除项记录在Core构建报告中。
