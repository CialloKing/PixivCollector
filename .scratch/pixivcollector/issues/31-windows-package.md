# 31: Windows 便携包

**What to build:** 用户解压 Windows x64 便携包后能启动 PixivCollector 和 PixivCollectorCLI，离线使用图库，并按说明手动检查更新或回退。

**Blocked by:** [25 Ugoira 播放与转换](25-ugoira-playback.md)、[26 CLI 与 GUI 协同运行](26-cli-coordination.md)

**Status:** 本地候选包已验证 · [交付证据](../../../docs/evidence-v1.0.0/contents.sha256) · 双干净系统待测

目标版本 v1.0.0 · 需求 Q1、Q2、Q11、Q59、Q62、Q67、Q68 · 验收 A01、A14、A15

## 验收条件

- [x] 从独立 Release 暂存区生成带版本号的 ZIP 和 SHA-256 校验文件，独立复算摘要。检查依赖、插件、媒体格式、语言资源及许可证。
- [ ] 干净环境无开发工具、Python 或浏览器扩展也能运行 GUI 和 CLI。缺少 WebView2 时离线图库可用，登录入口提供官方安装说明。
- [x] 包内排除测试程序、样本、真实图库、日志、开发机路径、个人配置及凭据。附中文使用、故障排查、升级和恢复说明。
- [x] 演练手动更新及回退，保留原图库和非敏感设置，不自动替换运行中的程序。未完成真实双系统验证时注明未测环境。
