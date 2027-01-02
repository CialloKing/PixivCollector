# Windows x64 便携版使用说明

这是 PixivCollector 的本地候选包。Windows 10 x64 开发机已用于本地测试。Windows 10/11 全新系统和真实账号流程仍需验证。请先用图库副本试用。

## 核对与启动

1. 在维护者提供的发行页手动查看版本记录，核对来源。没有自动更新服务。将 ZIP 和同名 .sha256 放在同一目录，在 PowerShell 运行下方命令。摘要不符时停止解压。摘要只能验证文件一致性。
2. 解压全部文件到有写权限的新目录，保留 DLL 和插件子目录。启动 `PixivCollector.exe`，点「添加已有目录」，完成索引后搜索 PID、标签或短词。双击作品读图。命令行可运行 `.\PixivCollectorCLI.exe task list --json`。两者都不需要 Python 或浏览器扩展。
3. 默认配置写入 `config/settings.json`，数据库为 `data/library.db`。相对路径从程序根目录计算。请在归档管理中核对自定义路径、默认写入盘和备份位置。原图继续保存在所选目录。详见同目录 README。

桌面端和命令行共用一份 `PixivCollectorRuntime.dll`。升级前请退出托盘程序并结束命令行任务。将同一包中的 `PixivCollector.exe`、`PixivCollectorCLI.exe` 和运行库放在同一目录，避免混用不同版本。

```powershell
$file = 'PixivCollector-v1.0.0-windows-x64.zip'
$expected = ((Get-Content -LiteralPath "$file.sha256" -Raw) -split '\s+')[0]
if ((Get-FileHash -Algorithm SHA256 -LiteralPath $file).Hash -ne $expected) { throw '摘要不符' }
```

## 备份与恢复图库

1. 在「备份与恢复」中另存快照并导出个人整理。快照不含原图，请单独备份原图、作品 JSON、动图 ZIP 和帧表。
2. 恢复前暂停任务，退出其他写入程序，保留数据库及同名 WAL 等文件。若图库打不开，在启动提示中选择「打开其他图库」，打开可用图库或新建空库。
3. 将快照恢复到新文件。若没有可用快照，可用原图和 JSON 重建，再导入个人整理。仅重新扫描无法找回人工确认记录和任务历史。
4. 在「图库目录 → 存储与缓存」选择恢复后的图库，完全退出后重启。核对作品、页序、评分和目录，重新登录后再恢复任务。

## 故障排查

- 缺 DLL、平台插件或图片无法解码时，请重新校验并完整解压，避免混用不同版本。界面中文、主题和图标内置。Qt 通用按钮可能显示英文。读图采用 Qt 和 Windows WIC，未附 libvips。
- 默认 OAuth 在系统浏览器打开授权页。Android 公开参数预设尚未完成实站授权验证，若未返回可点「改用网页登录」。仅内置网页登录需要程序旁的 WebView2Loader.dll 和系统 Evergreen Runtime。请按账号面板的[微软安装说明](https://developer.microsoft.com/microsoft-edge/webview2/)处理。离线导入、检索和阅读无需登录。
- 提示图库被占用时，先核对托盘、命令行任务和目录权限。不要手动清理正在使用的锁文件。盘符或目录改变时先重新定位并核实卷身份，勿直接删除离线记录。
- 缩略图异常可在「存储与缓存」重建。来源盘离线时请先接回。转换失败时检查 FFmpeg 及配套 DLL 是否齐全、临时目录是否可写。请保留原帧和帧表。
- 版本与许可见 `DEPENDENCIES.txt`、`licenses/` 和 `LICENSE`。本项目与 pixiv 官方无隶属关系。本地验证未覆盖真实站点可用性，名称、第三方分发条件及对应源码交付仍待复核。
