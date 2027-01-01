# 32: 正式版本综合验收

**What to build:** 汇总同一候选版本的验收报告，分别列出本地开发、真实联网和公开发布的结论。维护者能追溯到具体需求、提交、环境和证据，判断是否达到 v1.0.0 交付标准。

**Blocked by:**

- [01 桌面应用首次启动](01-desktop-startup.md)
- [03 导入已有图片目录](03-library-import.md)
- [04 多磁盘与增量索引](04-incremental-scan.md)
- [05 高清图片查看器](05-image-viewer.md)
- [06 收藏与批量整理](06-collection-management.md)
- [07 高级搜索与智能分类](07-smart-search.md)
- [08 官方网页登录](08-web-login.md)
- [09 多账号共享图库](09-account-isolation.md)
- [10 创建与预览下载任务](10-task-preview.md)
- [11 单文件原图下载与归档](11-original-archive.md)
- [12 并发下载与故障恢复](12-download-recovery.md)
- [13 可视化智能筛选器](13-smart-filters.md)
- [14 Pixiv 作品接入](14-pixiv-artworks.md)
- [15 画师作品批量任务](15-artist-downloads.md)
- [16 标签与排行榜任务](16-search-rankings.md)
- [17 收藏夹与关注任务](17-bookmarks-following.md)
- [18 定时任务与托盘运行](18-tray-scheduler.md)
- [19 画师订阅与增量更新](19-artist-subscriptions.md)
- [20 热度重新评估](20-popularity-review.md)
- [21 完全重复文件管理](21-exact-duplicates.md)
- [22 相似图片审核](22-similarity-review.md)
- [23 作品可用性检查](23-availability-check.md)
- [24 第三方备份查找](24-alternate-sources.md)
- [25 Ugoira 播放与转换](25-ugoira-playback.md)
- [26 CLI 与 GUI 协同运行](26-cli-coordination.md)
- [27 文件完整性巡检](27-integrity-check.md)
- [28 数据备份与灾难恢复](28-backup-restore.md)
- [29 首页统计与缓存管理](29-dashboard-cache.md)
- [30 百万级图库性能优化](30-library-performance.md)
- [31 Windows 便携包](31-windows-package.md)

**Status:** 本地报告完成 · [候选综合验收](../../../docs/VALIDATION-v1.0.0.md) · 正式交付受阻

目标版本 v1.0.0 · 需求 Q1、Q6、Q26、Q59、Q66、Q68、Q69、Q70、Q71、Q72 · 验收 A01、A02、A03、A04、A05、A06、A07、A08、A09、A10、A11、A12、A13、A14、A15、A16

上述前置项按本地开发结果判断。工单 02 的核查记录供报告引用，站方回复和联网实测不阻塞本地候选包验收或报告编制。完成报告不代表全部正式验收项通过。

## 验收条件

- [x] 逐点核对 Q1～Q72 和 A01～A16。每项记录版本、提交、前置条件、操作、期望、实测和证据，区分未测、受阻、通过和失败。复核十阶段的可运行版本与提交记录。
- [ ] 在 Windows 10、11 x64 干净环境分别验证解压、GUI、CLI、核心业务及快照恢复。核对候选 ZIP 摘要、中文资料和依赖许可证。
- [x] 逐来源汇总官方登录、账号隔离、各入口和原图下载的真实验证结果，缺少实测时写明原因和待补证据。与受控演练、百万级索引和真实图库结果分列，命名与分发条件单列。
- [x] 用可丢弃副本复核下载中断、崩溃、离线、重复执行、去重删除、版本保留、迁移和灾难恢复。核对原图字节和全部引用，无已知数据丢失问题。
- [x] 列出性能目标、实测值、未解决问题及对交付的影响。任何必要验收点未通过时保留明确原因，不宣告全部通过。公开发布另行授权。
