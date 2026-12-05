# Chaos 文件管理

## Cube 功能包

文件管理支持 `/data` 及子目录浏览、八项分页、文件详情和文本或 HEX 预览。支持确认删除文件或空目录。版本 0.6.0 在提供名称输入扩展的 Chaos Core 上可新建目录，支持英文字母、数字、空格和常用符号。同名条目会保留，用户可修改名称重试。页面显示固件操作结果并刷新目录。Core、模块宿主及启动管理目录只提供浏览。图片预览、中文输入、重命名和实机验收待完成。

当前版本用 Chaos Core 的 C SDK 构建。P67 `3.101.043` 和 N67 `3.1.190` 使用各自的 `.cube`。只读版 0.4.0 仍适用于此前提供 Cube 文件预览的宿主。

```sh
python build.py --all --approve-cube all
```

实际投递包位于 Core 的 `dist/<target>/cube-intake/file_management.cube`。模块源码使用 Apache-2.0，沿用 Cube 包格式和 CBA1 ABI，通过 Chaos Core 的可选扩展使用共享键盘和后台文件操作。

在文件管理仓库可运行模块的主机回归：

```sh
clang -Wall -Wextra -Werror -I ../Chaos-Module-Core/sdk/include cube/main.c tests/cube_browser.c -o cube-browser-test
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
