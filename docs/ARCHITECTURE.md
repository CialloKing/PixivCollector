# 系统架构与工程约定

[需求索引](PRD.md) · Q1、Q2、Q11～13、Q20、Q62、Q65～68

PixivCollector 在本机运行。GUI 和 CLI 负责收集输入、发出命令和呈现结果。每个打开的图库由一个核心实例负责调度和写入。即使所有站点不可用，核心仍能独立扫描、查询、整理和校验文件。

## 进程与模块

```mermaid
flowchart TD
    GUI["桌面端 · Qt Widgets"] --> API["本机命令与事件接口"]
    CLI["命令行"] --> API
    API --> CORE["当前图库的核心实例"]
    CORE --> JOB["任务调度与恢复"]
    CORE --> LIB["图库与搜索"]
    CORE --> ARC["巡检、备份与迁移"]
    JOB --> ADP["来源适配器"]
    ADP --> NET["Qt Network"]
    ADP --> ACC["按账号隔离的会话"]
    JOB --> RULE["筛选与去重"]
    RULE --> DL["文件传输与校验"]
    DL --> NET
    DL --> LIB
    LIB --> DB[("SQLite 与 FTS5")]
    LIB --> FS["原图、元数据与缓存"]
    ARC --> DB
    ARC --> FS
```

### 工程目录

下表给出计划中的代码归属。按功能落地创建目录，不预建空模块。

| 路径 | 单一职责 |
|---|---|
| `apps/desktop/` | Qt 6 Widgets 主窗口、模型视图、快捷键、托盘、网页登录宿主与用户决策 |
| [`apps/desktop/components/`](../apps/desktop/components/README.md) | Qt 通用控件、主题、布局和交互反馈，由桌面与独立预览工具共享 |
| `apps/cli/` | 参数解析、标准输入输出、返回码、进度和取消 |
| `src/core/` | 生命周期、命令分派、配置、事件类型和本地进程通信 |
| `src/accounts/` | 账号身份、会话状态、OAuth 授权与刷新、WebView2 配置和 Windows 凭据保护 |
| `src/network/` | Qt Network 请求生命周期、代理、超时、全局带宽和来源限制 |
| `src/providers/` | `pixiv/`、`danbooru/`、`gelbooru/` 分别处理来源特有的数据和错误 |
| `src/scheduler/` | 调度、队列优先级、检查点、重试与热度重评 |
| `src/download/` | 临时文件、断点续传、原始字节校验及提交 |
| `src/filter/` | 筛选表达式、缺失字段处理、逐页决定和原因解释 |
| `src/library/` | 作品与页、目录导入、收藏、标签、搜索、个人分类和批量操作 |
| `src/database/` | SQLite 格式校验、建库、事务、检索索引和在线快照 |
| `src/image/` | libvips 解码、缩略图、分块读取、pHash 和 FFmpeg 转换 |
| `src/archive/` | 文件定位、JSON、版本、完整性巡检、来源核查、迁移和恢复 |
| `resources/` | `icons/`、`themes/`、`translations/` |
| `tests/`、`scripts/`、`docs/` | 精简回归、构建与验证入口、中文设计和使用资料 |

业务模块不持有窗口指针。界面通过稳定 ID 请求数据，后台只发送结果、进度和状态变化。Windows 专用的凭据、回收站、开机启动、网页登录实现留在平台边界，便于以后替换。首版交付范围为 Windows x64。

### 模块如何协作

| 输入 | 负责方 | 输出及边界 |
|---|---|---|
| 用户粘贴的 ID、URL 或清单 | 来源适配器 | 解析为来源、入口类型、对象 ID 和查询条件。不能识别的行返回行号与原因 |
| 来源、账号、范围、上次检查点 | 来源适配器 | 返回一批作品引用、来源关系、下一位置和是否结束。能力不可用时返回原因 |
| 作品引用 | 来源适配器 | 标准化作品元数据、页清单、版本线索及可用性，未知字段保持为空 |
| 元数据、任务配置快照、本地索引 | 筛选与图库 | 对各页给出下载、复用、排除、等待重评或待确认的决定及原因 |
| 页版本与指定账号 | 下载模块 | 在运行时获取有效传输信息，返回已校验临时文件或分类错误 |
| 已校验文件和来源关系 | 图库及归档 | 写入原图、版本、路径和引用，发出入库事件。完成后才对外报告文件成功 |
| 作品与失效页线索 | 辅助来源适配器 | 返回带证据的候选列表，保存需经过用户选择 |

适配器声明能力，例如列举作品、查询详情、检查状态、获取单页、查找候选。仅在对应能力可用时调度。站点模块无权决定目录、删除本地文件或修改用户分类。业务失败均携带稳定错误类别、作用域、可否重试、可选重试时间和面向用户的说明。详见[任务状态与恢复](DOWNLOAD.md)。

## GUI 与 CLI 共享核心

Windows 发行版将图库、调度、界面和 MCP 实现及其 Qt 资源链接到同一份 `PixivCollectorRuntime.dll`。两个 EXE 通过 [Runtime.h](../apps/Runtime.h) 声明的 `runDesktop` 和 `runCli` 传入启动参数并返回退出码。运行库只导出这两个 C 入口，Qt 对象都在库内管理。内部静态库仍可单独用于测试和组件预览。

两个程序各自运行在独立进程中，依靠图库锁和命名管道协调操作。

1. 解析配置并规范化图库路径，按路径获取单实例锁。持锁后校验图库格式。
2. 仅在获取锁失败时，CLI 才尝试通过本机用户范围的命名管道发送版本、请求 ID、命令和参数。管道名由固定前缀和规范化图库路径的摘要组成。接收方验证调用者、协议及图库标识。扫描、巡检和任务控制返回操作编号。持锁端显示进度，远程命令等待最终响应。
3. 没有实例时，GUI 或 CLI 自行持有锁并启动核心。独立 CLI 默认等到所提交的操作结束，遇到需网页登录或人工确认的操作时说明原因并返回，保留可恢复状态。
4. 锁被占用但通信失败时，向用户报告图库被占用或通信失败。禁止启动第二个写入实例。重发同一请求 ID 时返回原任务，避免重复执行。
5. GUI 仅关闭窗口时继续托盘运行。明确退出时停止接收新任务，保存检查点，等候文件和数据库到达安全边界，通知等待中的 CLI，再释放连接和锁。不会安装后台服务。

### CLI 约定

v0.9.0 支持以下命令。使用 `--help` 查看完整参数。

```powershell
PixivCollectorCLI.exe library scan --root "E:\P站下载\Pixiv"
PixivCollectorCLI.exe task list --json
PixivCollectorCLI.exe task run 12
PixivCollectorCLI.exe task pause 12
PixivCollectorCLI.exe task resume 12
PixivCollectorCLI.exe archive verify --json
```

`--json` 时标准输出只写一份 UTF-8 JSON 结果，诊断和进度写标准错误。示例数值仅用于说明结构。

```json
{
  "schemaVersion": 1,
  "command": "task list",
  "code": 0,
  "items": [
    {"id": 12, "state": "paused", "completed": 19, "total": 20}
  ],
  "errors": []
}
```

退出码为 `0` 成功、`1` 操作失败、`2` 参数或配置错误、`3` 需用户操作、`4` 部分失败、`5` 已取消或中断。CLI 与 GUI 共用同一套路径校验、账号权限和删除保护。认证材料不作为命令行参数传递。

## 并发与资源边界

- GUI 线程只处理界面事件和可见区域的模型变更。滚动或换页时取消过期请求，使用查询代次丢弃迟到结果。
- 网络对象归属于其事件循环。请求按来源、账号和任务标识传递，进度合并后送至界面。任务并发和文件并发分别计数。
- CPU 密集的解码、缩放、哈希进入有界工作队列，按磁盘限制扫描并发。查看器请求优先于缩略图预热和历史巡检。队列饱和时暂停继续生产任务。
- SQLite 写操作在核心内串行执行，读取使用线程自身的连接。下载、文件复制、网络等待和用户确认不占用写事务。按页或小批提交，细节见[数据库设计](DATABASE.md)。
- 大文件流式读写。读图缓存按解码后的字节数限额，后台工作可暂停。FFmpeg 作为受管理的子进程运行，参数分项传入，捕获退出码，可取消。

## 配置与目录

默认便携包的逻辑布局如下。自定义目录优先，WebView2 账号数据和凭据另存于当前 Windows 用户环境。

```text
PixivCollector/
  PixivCollector.exe
  PixivCollectorCLI.exe
  PixivCollectorRuntime.dll
  config/
    settings.json
    shortcuts.json
    filters/
    templates/
    providers/
  data/
    library.db
    backups/
  cache/
    thumbnails/
  temp/
  logs/
  translations/
  licenses/
```

原图根目录由用户指定，支持多个。便携配置的相对路径以配置所属的便携根目录为基准，独立于启动时工作目录。程序目录只读时提示选择可写的数据目录，不自动另建空图库。下载临时文件优先与最终目标同卷，详见[文件提交协议](STORAGE.md)。

```json
{
  "schemaVersion": 1,
  "library": {"database": "data/library.db", "backups": "data/backups"},
  "cache": {"thumbnails": "cache/thumbnails", "temp": "temp"},
  "network": {"proxyMode": "system"},
  "download": {"parallelTasks": 2, "parallelFiles": 3, "bytesPerSecond": 0},
  "ui": {"language": "zh-CN", "theme": "system", "density": "standard", "scale": 100, "accent": "", "animations": true},
  "background": {"closeToTray": true, "startAtLogin": false}
}
```

配置从低到高依次为程序默认值、全局、来源、账号、任务、单次运行参数。缺失的键继承，显式的 `false` 或 `0` 保留含义，上例带宽 `0` 表示无限制。对象按键合并，数组整体覆盖。只有任务可配置的字段允许覆盖，全局资源上限、来源权限、凭据隔离和文件保护始终生效。

每次运行保存脱敏后的有效参数、预设版本及其来源。恢复原运行沿用快照，新执行才采用修改后的规则。导入先校验类型、版本、路径与冲突，展示变更，备份后原子替换。未知新版本保留原文件并提示升级。恢复默认设置只影响选中的配置，不删除原图、任务历史或个人整理记录。

## 构建与维护

采用 C++20、CMake、CMakePresets 和带版本基线的 [vcpkg 清单](../vcpkg.json)。桌面使用 Qt 6 Widgets 和 SVG，图库使用启用 FTS5 的 SQLite。[v0.4.0](VALIDATION-v0.4.0.md) 使用 WebView2 SDK、系统 Evergreen 运行时和当前用户范围的 DPAPI。[v0.5.0](VALIDATION-v0.5.0.md) 使用 Qt Network 和 Windows Schannel 传输原图，账号绑定的网页数据由 WebView2 同源读取。按后续工单接入 libvips、libarchive 和 FFmpeg。各依赖通过正式安装包或固定的来源解析，禁止引用另一仓库的构建目录。

- C/C++ 的左花括号另起一行，`if` 显式使用花括号。必要注释解释约束和原因。
- 复用同一套配置、筛选、命名和错误分类逻辑。关注模块输入输出，按职责拆分，避免引入无实际使用者的抽象。
- 每个独立小工作以中文提交。针对状态恢复、文件安全和关键查询保留精简回归，测试资源与发布目标隔离。
- 保留仓库 [GPLv3 许可证](../LICENSE)，核对实际随包依赖的许可证、构建选项和分发要求。依赖和许可证清单进入[发布检查](ROADMAP.md)。
