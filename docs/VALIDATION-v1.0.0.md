# v1.0.0 候选版综合验收

2027-01-01（UTC+8） · Windows 10 x64 19045 · VS 2026 / MSVC 19.52 · Qt 6.12.1 · Release x64

| 范围 | 结论 |
|---|---|
| 本地开发 | **通过所列受控场景**。已交付索引优化、可解压候选包、恢复演练和逐项报告。技术栈和环境缺口见下表。 |
| 真实联网 | **未测**真实账号及站点传输。部分入口仍受站点使用范围核查阻碍。受控结果仅覆盖本地行为。 |
| 正式交付 | **受阻**。干净双系统、真实图库与联网、命名和第三方分发条件尚未全部核实。未推送，未发布。 |

## 复核入口

以下 Q、A 及联网表统一使用代码 `27d50f6`，便携说明 `b494891`，打包脚本 `28a21f4`，默认使用本机一次性副本，未改动个人图库。旧阶段另列。目录和原始日志以仓库为基准。

| 证据 | 前置、操作和判定 |
|---|---|
| [构建](evidence-v1.0.0/build.txt) | Git 导出源码至空目录，复用锁定基线已安装的 x64-windows-release 依赖，关闭本轮清单安装。按 windows-x64 预设构建，CTest 连续运行三轮，5 组共 15 次通过。 |
| [测试和演练摘要](evidence-v1.0.0/results.txt) | 将测试程序、QtTest 和离屏插件另放在解压副本，使用包中 DLL 和 FFmpeg，PATH 仅保留副本和系统目录。5 组再跑一次，48 个通过项含初始化和清理，0 失败、0 跳过。离屏插件有字体目录及窗口能力警告。摘要仅保留用例结果及脱敏演练输出。 |
| [包文件摘要](evidence-v1.0.0/contents.sha256) · [构建参数](evidence-v1.0.0/DEPENDENCIES.txt) | 按清单取两个程序、运行库、插件、媒体工具、文档与许可。独立检查 ZIP、解压内容及调试路径。 |
| [性能](performance/README.md) | 同库升级，核对 3 轮基线、5 轮候选及两次 60 秒滚动。分别列出窗口、搜索、首图、缓存、CPU 和内存。 |
| 用例定位 | 下表 S、L、D、M、U 分别指 [settings](../tests/settings_test.cpp)、[library](../tests/library_test.cpp)、[download](../tests/download_test.cpp)、[media](../tests/media_test.cpp)、[desktop](../tests/desktop_test.cpp)。后接函数名。accept、flow、edges、ipc、audit、exports2、probe2 对应摘要同名段。 |

## 包与环境

- `PixivCollector-v1.0.0-windows-x64.zip` 为 112,712,694 字节。伴随文件 `.zip.sha256` 的摘要为 `0b6e1ee66754400f0c044d5f6e5013cc30ec95bdfd432c6b608a67c1e2e61e8e`。PowerShell Get-FileHash、Python hashlib 独立复算一致。ZIP CRC 正常，解压后 66 个文件与条目逐字节一致，共 278,701,928 字节。
- [打包脚本](../tools/package.py)使用全新暂存区，检查 x64 架构、导入依赖和编码器。移除未签名依赖副本里 PDB 和 Qt 源文件诊断名中的开发机目录，保留已签名组件原件。逐项核对清单，并扫描用户目录、工作区和依赖构建路径的窄字符及 UTF-16LE 文本。未混入测试程序、样本、日志、图库、个人配置、浏览器资料或凭据。
- 包含 VC145 CRT、Qt Widgets/SVG/Network、qwindows、Schannel、GIF/JPEG/WebP 插件、SQLite、libarchive、WebView2Loader、FFmpeg 9.0.2 和配套 DLL。简体中文界面与样式资源内置，无独立 Qt 中文翻译包，通用对话框可能显示英文。附 GPLv3、18 份 vcpkg 许可与 FFmpeg 许可。[使用与恢复](PORTABLE.md)及中文 README 随包。
- FFmpeg 配置含 GPL、version3、shared、libx264 和 libvpx。包内许可文件未覆盖公开分发前所有核查工作。仍需复核 FFmpeg 外部编解码库及对应源码、Qt 动态库替换和源码交付、微软运行库及 SDK 再分发条件。名称和展示风险见[来源记录](SOURCES.md)及[接入边界](SECURITY.md)。

| 环境 | 操作和预期 | 实测及状态 |
|---|---|---|
| Windows 10 19045 x64 开发机 | 独立解压，系统 PATH，离线启动、CLI、导入、重启、更新和回退 | 通过，见 accept、ipc、edges。未卸载开发工具或系统组件 |
| Windows 10 x64 全新系统 | 无开发工具、Python、扩展，验证上述操作及系统未安装 WebView2 时的登录提示 | 未测，只有开发机。移除副本中 Loader 后离线启动、导入和生成缩略图通过 |
| Windows 11 x64 全新系统 | 同上，另测跨 DPI、升级和快照回退 | 未测，无独立系统 |

## 数据与异常演练

1. **升级回退**。将第 9 版合成库用 SQLite backup 复制到新程序目录。启动两次，检查新库、第 9 版升级前快照和第 10 版每日快照。再把升级前快照复制到独立 v0.9.0 目录并启动。四处均通过完整性、外键和正常关闭检查。比较 14 张表，6 件作品、8 页、8 个文件、8 条有效引用、8 条原图版本、11 条来源、8 次任务和 24 条任务页均保持。深色、110% 缩放和宽松密度保持。该样本本地标记表为空，带评分的恢复另见 D.original。
2. **中断和崩溃**。回环响应覆盖正确 206、完整 200、区间错误与 ETag 改变，结果均为 abcdef。归档后移除测试库登记再执行，复用落盘原图，修复缺失侧车时请求数仍为 1。CLI 以 512 KiB/s 巡检 20 页，确认运行中及未正常退出标记后强制结束该子进程。重新打开转为暂停，按原编号续跑成功。未强制断电或逐指令注入崩溃。
3. **字节和引用**。20 张 PNG 共 3,245,160 字节，重复扫描后一个 PID、20 条位置及引用，p0～p19 无缺口，封面 p0。逐项比对文件名、长度、独立 SHA-256 及数据库摘要，崩溃恢复后再次复核。另测共享、硬链接、移除单个引用、回收失败和旧版本保留。以上样本未发现非预期丢失。
4. **恢复和介质**。离线根目录、快照盘失联、同长度损坏、缺页、孤立文件、锁不可写分别验证。用 C、D 两个实际卷执行先备份后移动，迁移前后 2 件作品合计 326 字节。420 个模拟日期轮换后保留 20 份快照。另测从原图和档案重建及个人数据导入。
5. **动图**。候选核心配合受控站点响应，包内 FFmpeg 编码，独立 ffprobe 及解码核对。5 种转换的三帧均为绿、红、蓝，时长 70、120、210 ms。原包和帧表导出前后字节一致。旧演练脚本最初监视旧临时目录，未触发取消。改用独立帧目录并隔离缺少 FFmpeg 的用例后复测通过，未改候选代码。

## A01～A16 场景

每行的通过仅覆盖已列操作。未覆盖项另标未测、受阻或失败。完整目标见[验收标准](ACCEPTANCE.md)。

| 场景 | 输入与操作 → 预期 | 实测、状态和证据 |
|---|---|---|
| A01 | 独立包、移走 Loader → 离线读写正常 | 通过，中文路径、导入及缩略图正常。干净双系统未测，accept |
| A02 | 多目录、冲突和离线复扫 → 不误删 | 通过，9 文件、7 作品、3 待识别，80 页可续扫，L.import/resume/roots |
| A03 | 原图、20 页、历史与动图 → 保序可恢复 | 通过，20 页本地导入及 6 种导出，accept、D.original、M.archiveFrames、probe2。20 页实站下载未测 |
| A04 | 两个受控身份 → 一方过期不影响另一方 | 通过，单份文件两条来源，L.accounts、D.engine。实站未测 |
| A05 | 直接、预览、仅建档 → 入口解析及范围正确 | 通过，D.sources/input/preview/original、flow。各来源实测见下表 |
| A06 | 续传、网络等待、落盘中断 → 不覆盖完好文件 | 通过，D.transfer/original、flow、accept。真实断电、外部代理未测 |
| A07 | 历史和未来订阅、逾期 → 只补跑一次 | 通过，D.schedules/subscriptions/calendar。系统休眠与开机自启未测 |
| A08 | 20 页规则、未知字段、重评 → 结果明确且幂等 | 通过，20/0/0/5，阈值 1000 只入队一次，D.filtering/popularity |
| A09 | 三栏、六布局、快捷键和漫画 → 布局可恢复、选中不丢 | 通过，U.startup/reader/waterfall/removeHighDpiScreen。物理多屏未测 |
| A10 | 标记、短词、改名冲突 → 匹配正确并保护已存在文件 | 通过，L.import/search/fileChanges、U.reader。全部批量组合未测 |
| A11 | 同内容与相似图 → 区分审核、共享和移除 | 通过，L.sharedCopies/similarity、D.original。真实系统回收站本轮未测 |
| A12 | 受限账号及第三方缺页 → 需确认且不充当原件 | 通过，D.availability/backupEvidence、exports2。两站真实访问未测 |
| A13 | 迁移、恢复、缓存和统计 → 引用和物理占用一致 | 通过，audit、edges、L.migrate/recovery/inspection、U.waterfall |
| A14 | GUI 持锁、并发同号 CLI → 操作唯一，配置不破坏 | 通过，ipc、S.inheritance/rejectAndPreserve。独立 CLI 可查询并巡检 |
| A15 | 独立构建、核包、回退 → 可复核交付物 | 通过本机检查，见构建、清单和 accept。公开分发受阻 |
| A16 | 百万页及实文件 → 测量时间、资源、恢复、摘要 | 已建索引和受控文件通过所列目标。实屏、冷缓存、个人图库和 10 TB 实物未测，见性能报告 |

## 真实来源单独判定

候选日期同上。没有使用个人账号或真实站点传输，未测项没有数量或完整率结论。受阻依据为[工单 02 的项目核查记录](SOURCES.md)，本轮未重新核定站点政策。历史登录页能打开不能证明账号可用。

| 入口 | 本地证据 | 真实结论与待补证据 |
|---|---|---|
| 官方登录、双账号 | U.loginTargets、L.accounts | 未测，需用户交互、两个独立配置重启及单独退出 |
| 作品 ID、链接、清单 | D.input/preview、flow | 受阻，需明确允许范围并比对有效、无效行及页清单 |
| 单页、多页、动图原件 | D.transfer/original、M.archiveFrames | 受阻，需逐页授权来源、版本、长度及原件摘要 |
| 画师主页与订阅 | D.sources/subscriptions | 受阻，需历史范围、新增、旧版和缺页对照 |
| 标签搜索 | D.sources/engine | 受阻，需真实条件、分页和数量 |
| 排行榜 | D.sources | 受阻，需真实日期、榜种和排名 |
| 收藏夹 | D.schedules、flow | 受阻，需新增旧作和取消收藏证据 |
| 关注列表 | D.sources、flow | 受阻，需分页、关系变更和中断恢复 |
| 关注新作 | D.sources、flow | 受阻，需独立增量范围和去重结果 |
| Danbooru | D.backupEvidence、exports2 | 未测，需核实允许范围、真实认证、来源证据和保存条件 |
| Gelbooru | D.backupEvidence、exports2 | 未测，需独立核实认证、页码、空结果及限流行为 |

## 需求与阶段

[Q1～Q72 逐项结果](REQUIREMENTS-v1.0.0.md)与本报告共用候选、环境和证据。以下为历史运行记录。已逐项核实所列提交均为当前分支祖先，旧版本运行情况来自相应阶段记录。本轮重新运行了 v0.9.0 回退和 v1.0.0 候选。

| 阶段 | 代码 | 运行证据 |
|---|---|---|
| v0.1.0 | 8f15f55 | [三栏启动](VALIDATION-v0.1.0.md) |
| v0.2.0 | 2cc1bd3 | [原地扫描](VALIDATION-v0.2.0.md) |
| v0.3.0 | 5a4555b | [阅读与整理](VALIDATION-v0.3.0.md) |
| v0.4.0 | 670146e | [登录窗口](VALIDATION-v0.4.0.md) |
| v0.5.0 | 788fbee | [任务和传输](VALIDATION-v0.5.0.md) |
| v0.6.0 | 7e7974b | [订阅与调度](VALIDATION-v0.6.0.md) |
| v0.7.0 | 5746a95 | [副本与审核](VALIDATION-v0.7.0.md) |
| v0.8.0 | 707f677 | [第三方与动图](VALIDATION-v0.8.0.md) |
| v0.9.0 | 751e466 | [双入口与恢复](VALIDATION-v0.9.0.md) |
| v1.0.0 | 27d50f6 | [候选复测](evidence-v1.0.0/results.txt) |
