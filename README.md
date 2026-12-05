# Chaos 文件管理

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
