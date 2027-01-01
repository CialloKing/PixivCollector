# PixivCollector

面向 Windows 10/11 x64 的个人插画收藏与归档桌面软件。计划支持多账号、作品筛选、批量下载、画师订阅、离线图库和长期归档。桌面端与命令行共用同一套任务和图库逻辑。

**v0.3.0 支持离线导入、原图阅读、检索和批量整理。** 首次打开选择「添加已有目录」，确认范围后建立索引。原文件留在原处，重复文件也会保留。

## 使用图库

- **阅读**　双击或按 Enter 打开原图，Space 快速预览，F11 全屏，Esc 返回。阅读器支持单页、双页、连续滚动和从右向左翻页。
- **检索**　输入文字、PID 或 `tag:猫 rating:>=4`。从「筛选」编辑组合条件，把常用条件保存为智能分类。切换视图和排序会保留条件。
- **整理**　Ctrl+D 切换本地收藏，1～5 评分，0 清除。Ctrl+A 选择当前结果，批量操作先预览。Ctrl+Z 可撤销未被后续修改的标记、改名或移动。

- **添加目录**　从空图库、左侧「归档管理」或作品区右上角的文件夹按钮进入。扫描包含子目录，跳过链接，支持 JPEG、PNG、GIF、BMP 和 WebP。可先预览命名规则，如 `{title}-{pid}-{page}.{ext}`。带目录的规则从所选根目录算起。
- **浏览和确认**　同一 PID 的图片合并为一张卡片。`Ctrl` + 滚轮调整卡片大小。单击查看详情，在下拉框中选择页或副本，查看路径、摘要和识别依据，点击「定位文件」打开资源管理器。在「待识别」中填写 PID 和从 0 开始的页号，点「确认归属」。页号未知时留空。
- **更新目录**　「归档管理」可查看剩余空间、设置默认归档目录、增量扫描或全量复查。扫描中可暂停，关闭主窗口即退出，重启后在此继续。换盘符后用「重新定位」选择原目录。按 `Ctrl+R` 可刷新索引显示和目录在线状态。
- **调整布局**　拖动分隔线调整侧栏宽度，点击顶栏两端按钮折叠或展开。按 `Ctrl+,` 预览主题、密度和缩放，保存后重启保留布局。

## Windows x64 构建

安装 Visual Studio 2026 的 C++ 桌面开发工具、Windows SDK、vcpkg 和 CMake 4.2 或更高版本。在仓库根目录运行以下 PowerShell 命令。示例使用 Community 版附带的 vcpkg，其他安装位置请调整首行。首次配置需要下载依赖或命中本机 vcpkg 缓存。

```powershell
$env:VCPKG_ROOT = "$env:ProgramFiles\Microsoft Visual Studio\18\Community\VC\vcpkg"
cmake --preset windows-x64
cmake --build --preset windows-x64 --parallel 4
ctest --preset windows-x64
& .\out\windows-x64\Release\PixivCollector.exe
```

默认配置在程序旁的 `config/settings.json`，索引在 `data/library.db`，缩略图在数据库旁的 `library.db.thumbnails`。若已配置 `library.database`，相对路径以便携根目录为基准。升级时请保留数据目录，人工确认记录只存在数据库中。外观导入可取消，保存前会备份已有配置到 `settings.json.bak`。

构建与验证见 [v0.3.0 阅读与整理](docs/VALIDATION-v0.3.0.md)、[v0.2.0 图库验收](docs/VALIDATION-v0.2.0.md)和 [v0.1.0 桌面验收](docs/VALIDATION-v0.1.0.md)。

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
