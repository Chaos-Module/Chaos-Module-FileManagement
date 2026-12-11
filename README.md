# Chaos 文件管理

## Cube 功能包

通过 Chaos Core 的 Cube 宿主打开文件管理。0.5.2 向宿主报告目录深度和文本、HEX 预览页码。支持该接口的 Core 会用返回按钮和右滑回到父目录，用单独的双向分页动效切换相邻页，并恢复同一目录和页码的滚动位置。刷新后保留当前页，页码失效时回到第一页。P67 `3.101.043`、N67 `3.1.190` 使用同一业务源码按精确目标独立编译，真机验收待完成。

文件菜单和查看页按 Figma 25:165、25:225、25:281、25:307、37:395 实现，全部控件由宿主调用共享组件。
文本以256字节为基准翻页，跨页UTF-8字符不截断或重复，识别BOM、规范CRLF/CR与Tab；非UTF-8/二进制提示使用HEX。
HEX每页32字节，显示绝对偏移、四字节一行和可打印ASCII。两者最多查看前1MiB，末页禁用下一页。
图片由宿主内置解码PNG/JPEG/BMP，按比例缩到284×440且不放大小图，退出释放；文件上限256KiB、
单边1024、总像素262144和解码临时分配2MiB，损坏/不支持/超限/内存不足显示真实错误。
删除先进入独立确认页，展示完整目标路径，右上角按钮确认后才执行。宿主一次性确认约束、路径与类型复核，
只删除普通文件，不递归删除目录、不跟随链接；成功回到目录刷新，失败保留错误并可重试。重命名尚未实现。

当前使用Chaos SDK的可选48字节文件工具尾表（原20/24/28字节Cube前缀保持兼容）。旧宿主仍可浏览目录，
文件菜单提示宿主不支持新操作；图片/删除/分页不会调用不存在的回调。请通过Core构建：

```sh
python3 build.py --all --approve-cube all
```

产物位于Core的 `dist/<target>/cube-intake/`。模块源码使用Apache-2.0，采用本仓SDK与独立编写的构建器。

在文件管理仓库可运行模块的主机回归：

```sh
clang -Wall -Wextra -Werror -I ../../sdk/include cube/main.c tests/cube_browser.c -o /tmp/cube-browser-test
/tmp/cube-browser-test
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
