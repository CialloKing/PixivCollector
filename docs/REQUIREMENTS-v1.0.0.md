# v1.0.0 需求复核

> 本文记录格式重置前的候选版。旧库升级及回退结果仅适用于当时的构建。[当前图库格式](DATABASE.md) 已重置为第 1 版，不兼容此前的开发库。

以下每行均对应 2027-01-01、`27d50f6`、Windows 10 19045 x64 Release、本地合成数据及受控响应。环境、打包提交、缩写和 A01～A16 见[综合验收](VALIDATION-v1.0.0.md)。用例名对应[候选测试及演练记录](evidence-v1.0.0/results.txt)。标为代码复核的行只说明静态检查范围。各入口真实结果独立列在综合验收中。

| 需求 | 前置与操作 → 期望 | 结果和证据 |
|---|---|---|
| Q1 | 两套 x64 干净系统解压 → 双入口可用 | 开发机通过，干净 Windows 10/11 未测。accept、ipc |
| Q2 | 无 Loader、无账号导入检索 → 仍能读图整理 | 通过。20 页目录编目及缓存正常，离线收藏和阅读见 accept、U.reader |
| Q3 | Pixiv 受控清单 → 本地任务可推进 | 通过。作品、画师及列表解析见 D.sources/input、flow |
| Q4 | 单图、漫画、帧包 → 原件与时间表完整 | 通过。D.original、accept、M.archiveFrames、probe2 |
| Q5 | 原地多目录重复扫描 → 文件保持 | 通过。L.roots/import、accept，20 张两轮一致 |
| Q6 | 百万页、十万画师、10 TB → 可浏览且可暂停 | 合成规模和扫描续跑通过，真实 10 TB 未测。[性能记录](performance/README.md)、L.resume |
| Q7 | 列表缺项、作品失效 → 保留原件 | 通过。D.subscriptions 保留卡片，exports2 保留收藏与文件。实站变更未测 |
| Q8 | 两站候选 → 确认后才保存 | 通过。缺页拒绝直接入库，D.backupEvidence、exports2 |
| Q9 | 双身份切换、退出、重启 → 互不串号 | 受控身份通过，真实会话恢复未测。L.accounts、U.reader |
| Q10 | 首页、下载、订阅和归档 → 能进入对应面板 | 通过。U.reader/downloads/waterfall、exports2，完整导航见 MainWindow.cpp |
| Q11 | 核对技术栈 → 与约定的依赖一致 | **失败**。Qt、SQLite FTS5、WebView2 Loader、FFmpeg、SHA-256 和感知哈希有证据。解码为 Qt/WIC，未集成 libvips。FTS5 可建表，常用检索采用内存索引。见 CMakeLists.txt、Tile.cpp、L.migration |
| Q12 | 系统 PATH 运行 C++ 客户端 → 无需 Python 或扩展 | 通过本机隔离运行。accept、ipc，干净系统未测 |
| Q13 | CLI 扫描、任务、巡检 → 与 GUI 共用库 | 通过。ipc、edges，命令可独立完成 |
| Q14 | 不同配置到期一方 → 另一方继续 | 通过受控过期和配置隔离。L.accounts，真实过期未测 |
| Q15 | 两账号观察同作 → 原图共享、关系独立 | 通过。一文件两来源，收藏关注相反，L.accounts、flow |
| Q16 | 本地评分、标签变更 → 不写远端 | 本地保持通过。L.accounts、D.original，Collection.cpp 写入 local_work，未实站复核 |
| Q17 | 导入普通文件 → 可按原名读取 | 通过。accept 按原始路径重新计算 20 个摘要 |
| Q18 | 画师名含斜杠和自定义命名 → 合法 p0 路径 | 通过。D.input 得到 a_b (UID56)/42_p0.jpg，拒绝越界 |
| Q19 | 归档及既有目录复扫 → 每作品档案、原目录不新增 | 通过。D.original 单份 JSON 可修复，accept 原目录清单一致，CLI 关闭侧车设置保留 |
| Q20 | C/D 盘、暂离和重映射 → 保持可用 | 通过。audit 迁移 326 字节，L.migrate/resume。实际磁盘耗尽未测 |
| Q21 | 20 页同 PID → 一件作品、独立页状态 | 通过。accept 中 1 件 20 页，edges 区分缺页和未选页 |
| Q22 | 同内容及近似图 → 共享与审核分开 | 通过。D.original 共享同一文件，L.similarity 3 组可记忆决定 |
| Q23 | 移出、回收失败、忽略及黑名单 → 保护最后一份 | 通过受控分支。L.sharedCopies、D.original，真实回收站未测 |
| Q24 | 各入口和清单创建 → 一次性与计划可执行 | D.sources/input/schedules、flow 通过。所有入口逐一周期运行未测 |
| Q25 | 预览取消一页后重启 → 选择保持，直接与仅建档分离 | 通过。D.preview/original/engine，预览未选页跳过 |
| Q26 | 暂停、取消、重试、重复操作 → 持久且不重复落盘 | 通过。D.preview/original/schedules、flow、ipc。实际断电未测 |
| Q27 | 未关注画师订阅及导入 → 独立于线上关系 | 通过。D.subscriptions、U.downloads，导入为暂停。分组备注完整交互未测 |
| Q28 | 单人及批量订阅 → 默认全部及仅未来 | 默认值与批量样本通过。Plans.cpp、D.subscriptions。日期和最新 N 全流程未测 |
| Q29 | 不完整与完整清单 → 仅完整核对标缺席 | 通过。D.subscriptions，Plans.cpp 按月计算，下月实等待未测 |
| Q30 | 标签清空、版本差异 → 留历史，不擅自改名 | L.import、edges、M.archiveFrames 通过。真实远端同路径静默换图未测 |
| Q31 | 输入属性、尺寸、热度和未知字段 → 规则正确 | D.filtering、D.popularity 通过。Rules.cpp 全部字段排列未穷举 |
| Q32 | 组合规则编解码 → 往返一致并拒绝错误表达式 | 通过。D.filtering、L.search。DownloadForms.cpp 导入导出控件代码复核，整套界面往返未测 |
| Q33 | 20 页中第 1～5 页命中 → 四模式分开 | 通过。D.filtering 实得 20、0、0、5 |
| Q34 | AI 三态与未知值 → 未知不算非 AI | 通过。D.filtering、L.search。标签辅助判别未测 |
| Q35 | 热度 30→900→1000 → 第三天仅入队一次 | 通过。D.popularity 第 30 天不再触发，Tasks.h 默认 1、3、7、30 |
| Q36 | 两活跃任务及第三项暂停 → 有界并发、限速继承 | D.engine、flow 通过，预算 131072→65536 B/s。Engine.cpp 默认 3 文件和 2 任务，满负载抢占未测 |
| Q37 | 206、200、错区间、ETag 变化及重试 → 选定字节一致 | 通过。D.transfer 四次均为 abcdef，flow 耗尽后仅重试失败 |
| Q38 | 直连回环与代理设置 → 网络路径可区分 | 直连通过，D.original。系统、HTTP、SOCKS5、外部认证和诊断本轮未测 |
| Q39 | 间隔逾期、月末、Cron → 只补一次 | 通过。D.calendar/schedules 验证合并和无效日期，真实睡眠未测 |
| Q40 | 托盘驻留和明确退出 → 退出释放锁 | 关闭驻留后退出通过，ipc。Tray.cpp 默认驻留，原生菜单、免打扰、自启本轮未测 |
| Q41 | 主题、布局、缩放、移除副屏 → 状态恢复 | 通过。U.startup/removeHighDpiScreen、accept，物理多屏未测 |
| Q42 | 六种布局重排 → 选择和可绘制性保持 | 通过。U.waterfall 每种布局全选 12 件，首件不丢 |
| Q43 | 分块、多页、缺页、全屏 → 页面定位正确 | 通过。L.import、U.reader/waterfall。外部打开和长时间幻灯片未测 |
| Q44 | 原包播放、5 种转换和原样导出 → 时序与摘要一致 | 通过。M.conversions、exports2、probe2，三帧合计 400 ms |
| Q45 | 收藏、评分、分类、备注和隐藏 → 本地保留 | U.reader、L.import、D.original 通过所测标记。隐藏恢复及智能分类全界面未测 |
| Q46 | 原始标签、译名与别名合并 → 保留原文 | 通过。L.import 验证猫、小猫、ねこ，audit 统计两个标签 |
| Q47 | 一字、两字、链接、组合检索 → 不漏候选 | 通过。L.search/import 和性能记录。保存智能分类界面本轮未测 |
| Q48 | 改名冲突、移动撤销、复制与导出 → 不覆盖 | 通过。L.fileChanges、exports2。批量更新校验全组合未测 |
| Q49 | JSON、命名、嵌入及摘要冲突 → 待识别 | 通过。L.import/recognition，人工确认前 3 件待识别 |
| Q50 | 比较视图缩放、叠加和差异 → 保持人工决定 | 通过。U.reader 像素采样、L.similarity 变更内容重审 |
| Q51 | 独立副本、硬链接与统一引用 → 占用按物理文件 | 通过。L.sharedCopies 占用从两份降成一份，移除一个引用后另一份可读 |
| Q52 | 分账号输入 200/403/404/401/503 → 状态隔离 | 通过。D.availability、exports2，重复 404 保持疑似删除 |
| Q53 | 两站结果、缺页及人工确认 → 不擅自上传或保存 | 单件受控通过。D.backupEvidence、exports2。真实批量查询未测 |
| Q54 | 设置第三方首选 → 不计为补齐原件 | 通过。D.backupEvidence、exports2，原图首选记录保持 |
| Q55 | 限速巡检、暂停、崩溃、损坏 → 续跑并定位 | 通过。L.inspection、accept、edges。完整周期间隔未实等 |
| Q56 | 跨卷、快照、重建及恢复 → 保留数据并验证引用 | 通过。L.migrate/migration/recovery、audit、D.original，恢复到全新文件 |
| Q57 | 自定义缓存、限额和重建 → 保留用户文件 | 通过。S.roundTrip、U.waterfall、audit、exports2，未标记 PNG 保留 |
| Q58 | 已知两件、两卷及任务 → 首页统计吻合 | 通过。audit 1480 字节流量、1 成功 1 失败，U.reader 首页，L.sharedCopies 去重 |
| Q59 | 检查产品、程序与包名 → 统一名称 | 通过。contents.sha256 双入口名称一致。公开命名核查受阻 |
| Q60 | Qt 样式与密度 → 保留三档设置 | 通过。U.startup 紧凑，accept 标准及宽松，三档重启样本 |
| Q61 | 冲突与输入框优先 → 不误触阅读操作 | 通过。U.reader 保留输入和选中项。恢复默认整套交互未测 |
| Q62 | 显式零值及坏配置 → 正确继承、保留原件 | 通过。S.inheritance/roundTrip/rejectAndPreserve |
| Q63 | 配置移位、账号绑定变化 → 换机不复用凭据 | 受控通过。L.accounts 第二目录不识别旧绑定，accept 迁移外观。真实换机未测 |
| Q64 | 核对菜单、隐藏和上传入口 → 无独立隐私模式 | 代码复核通过。Organize.cpp、Backups.cpp，保留隐藏和人工确认 |
| Q65 | 两个 CLI 并发同号命令 → 共用持锁实例 | 通过。ipc 一轮扫描、一个任务，退出后独立查询可用 |
| Q66 | 检查版本差异、模块和小提交 → 工程规则保持 | 通过。见 Git 记录及独立构建。测量目标默认不构建 |
| Q67 | 清单锁定、独立构建、附许可 → 依赖可追溯 | 本地通过。build.txt、DEPENDENCIES.txt、contents.sha256。公开许可复核受阻 |
| Q68 | ZIP、独立复算、手动切换 → 支持回退 | 通过。accept 第 9→10→9 版，使用独立目录和升级前快照。未上线更新源 |
| Q69 | 分入口核对证据 → 本地与真实分列 | 通过。见综合验收真实来源表 |
| Q70 | 检查十阶段提交及启动记录 → 可追溯 | 通过。见综合验收阶段表，早期记录未当作本版实测 |
| Q71 | 统一环境测量并保留原始值 → 可复核 | 本机受控样本通过，见性能记录。系统冷缓存、实屏和真实库未测 |
| Q72 | 检查正式清单 → 全部满足才发布 | **受阻**。Q11 存在偏差，双干净系统、真实场景和分发核查未完成。详见综合验收 |
