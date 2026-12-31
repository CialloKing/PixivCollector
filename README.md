# PixivCollector

面向 Windows 10/11 x64 的个人插画收藏与归档桌面软件。计划支持多账号、作品筛选、批量下载、画师订阅、离线图库和长期归档。桌面端与命令行共用同一套任务和图库逻辑。

**v0.1.0 已可离线启动。** 默认进入简体中文空图库。拖动分隔线调整两侧宽度，点击顶栏两端的按钮折叠或展开侧栏。通过「设置」或 `Ctrl+,` 预览主题、密度和缩放，保存后重启保留布局。当前关闭窗口即退出。目录导入、登录、下载等灰显入口尚未开放。

## Windows x64 构建

安装 Visual Studio 2026 的 C++ 桌面开发工具、Windows SDK、vcpkg 和 CMake 4.2 或更高版本。在仓库根目录运行以下 PowerShell 命令。示例使用 Community 版附带的 vcpkg，其他安装位置请调整首行。首次配置需要下载依赖或命中本机 vcpkg 缓存。

```powershell
$env:VCPKG_ROOT = "$env:ProgramFiles\Microsoft Visual Studio\18\Community\VC\vcpkg"
cmake --preset windows-x64
cmake --build --preset windows-x64 --parallel 4
ctest --preset windows-x64
& .\out\windows-x64\Release\PixivCollector.exe
```

配置位于程序目录下的 `config/settings.json`，与启动工作目录无关。外观导入只接受「导出外观」生成的格式，确认保存前可取消。替换已有配置时，导入前的内容保留在 `settings.json.bak`。恢复默认外观会切回跟随系统、标准密度和 100% 缩放，保留图库及窗口布局。详见 [v0.1.0 验收记录](docs/VALIDATION-v0.1.0.md)。

## 开发范围

**本地开发与真实站点验证并行。** PixivCollector 按[开发计划](docs/ROADMAP.md)推进全部功能，包括 Pixiv 适配器、下载和订阅，无需先取得 Pixiv 官方自动采集许可。文档中的性能数值为验收目标。

## 从哪里读起

- 查看已确认的行为、默认值和范围，请从[产品需求与 Q1～Q72 索引](docs/PRD.md)开始。
- 如果关心旧图库是否会被改动、缺页怎样补齐、跨盘迁移和备份能恢复什么，请读[存储与归档](docs/STORAGE.md)。
- 如果准备按阶段开发或验收，请读[版本路线](docs/ROADMAP.md)和[验收矩阵](docs/ACCEPTANCE.md)。

| 文档 | 解决的问题 |
|---|---|
| [产品需求](docs/PRD.md) | 作品、任务和原图完整度如何定义，五轮访谈作出了哪些决定 |
| [系统架构](docs/ARCHITECTURE.md) | GUI、CLI 与核心如何协作，模块怎样分工，配置如何继承 |
| [数据库设计](docs/DATABASE.md) | 多账号如何共享作品，同一页的历史版本与多个文件位置怎样关联 |
| [桌面交互](docs/UI_DESIGN.md) | 如何浏览、搜索、阅读漫画、批量整理和审核相似图 |
| [下载与调度](docs/DOWNLOAD.md) | 如何筛选多页作品、跟踪订阅、重评热度和恢复中断 |
| [存储与归档](docs/STORAGE.md) | 如何导入旧目录、保存原件、核实第三方候选并恢复图库 |
| [账号与联网](docs/SECURITY.md) | 哪些数据可以迁移，哪些留在本机，来源和凭据如何隔离 |
| [数据源核查](docs/SOURCES.md) | 各站入口、程序访问限制、候选证据及分发前待办 |
| [版本路线](docs/ROADMAP.md) | v0.1.0 至 v1.0.0 各交付什么，如何打包、升级和回退 |
| [验收标准](docs/ACCEPTANCE.md) | 如何验证功能、真实站点、数据完整性、兼容性和百万级性能 |

## 使用与发布边界

PixivCollector 是独立第三方应用，由项目维护者开发和分发，与 pixiv 官方无隶属关系。Pixiv 为计划中的主要来源，Danbooru 和 Gelbooru 用于辅助查找失效作品的候选备份。原图与第三方取得的文件分别记录来源。

项目名称按访谈结论保留。实际站点访问与公开分发按各自适用范围核对，见[数据源核查](docs/SOURCES.md)和[账号与联网边界](docs/SECURITY.md)。未实测的入口单独标注，不影响本地构建和工单流转。

仓库采用 [GNU GPL v3](LICENSE)。
