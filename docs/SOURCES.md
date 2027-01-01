# v0.1.0 数据源接入核查

[工单 02](../.scratch/pixivcollector/issues/02-source-feasibility.md) · [账号隔离](SECURITY.md) · [验收 A05、A12、A15](ACCEPTANCE.md)

**用途为记录站点核查结果。** 工单 02 已完成。下文的“受阻”仅指核查当时对应入口的真实联网验证。取得 Pixiv 官方自动采集许可不属于本地软件开发的前置条件。所有功能按[技术依赖](ROADMAP.md)推进，包括来源适配、批量下载与周期任务。

**核对日期为 2026-12-31（UTC+8），适用于下表每一项。** 本次在 Windows 10 x64 上只读核对站点公开条款、帮助和登录入口。未提交凭据、调用作品接口、下载文件或启动周期任务。没有用参考项目、模拟数据或网页可见性推定权限。

## Pixiv

**2027-01-01 补测**　[v0.4.0 登录窗口](VALIDATION-v0.4.0.md)在独立空配置中打开官方登录页，WebView2 顶层导航返回 HTTP 200。未填写凭据或自动处理验证，随后清理该本机配置。下表保留首次核查记录。

[pixiv 注册商标指南](https://policies.pixiv.net/#brand)的应用与服务段落禁止用爬虫等程序收集作品，也禁止给服务器造成极端负荷。降低频率不能解除前一项限制。核查当时未确认自动采集、元数据访问、登录嵌入及会话复用的适用范围。下表区分网页可见行为与客户端仍待核实的实站能力。

| 入口及站点依据 | 单次访问与范围 | 实站验证记录与待核实事项 |
|---|---|---|
| [官方登录](https://accounts.pixiv.net/login) · [验证挑战](https://www.pixiv.help/hc/zh-cn/articles/38860105153561) | 可定位官方网页。WebView2 内用户交互、身份识别和双账号隔离未测 | 不自动登录或处理验证。先确认嵌入与复用条件，再测重启、失效和单账号退出 |
| [作品 ID](https://www.pixiv.help/hc/zh-cn/articles/235585168) · [详情不可见](https://www.pixiv.help/hc/zh-cn/articles/235585328) | 可从插画链接识别数字 ID。网页报错还可能是权限或环境问题。详情字段、页清单未测 | 自动复查受阻。需确认可查字段、修订标识及如何区分受限与删除 |
| [原图与作品权利](https://policies.pixiv.net/#brand) | 作品权利归创作者。未确认逐页原件、动图原包和帧资料的获取与保存许可 | 批量获取和补页受阻。确认传输渠道、授权与可保存范围后按页核实原始字节 |
| [画师 ID](https://www.pixiv.help/hc/zh-cn/articles/235583588) · [列表范围](https://www.pixiv.help/hc/zh-cn/articles/42890163268633) | 画师主页可识别用户 ID，作品列表受公开范围及浏览者设置影响 | 订阅与历史补齐受阻。需确认允许的分页、更新边界和缺项解释 |
| [作品搜索](https://www.pixiv.help/hc/zh-cn/articles/235646387) · [隐藏条件](https://www.pixiv.help/hc/zh-cn/articles/42890163268633) | 网页支持关键词组合与排除。结果受可见性限制 | 周期查询受阻。需核实允许的条件、结果上限与翻页方式 |
| [排行榜](https://www.pixiv.help/hc/zh-cn/articles/231286908) | 帮助说明公开作品的排名与日本时间更新点，历史范围未测 | 定时取榜受阻。需确认榜种、可查日期和频率，公布时间不能推定调用额度 |
| [收藏](https://www.pixiv.help/hc/zh-cn/articles/235646967) | 网页区分公开与不公开收藏，私有列表仅限本人 | 同步受阻。需确认本人授权范围，并单测新收藏旧作品、取消收藏和账号隔离 |
| [关注列表](https://www.pixiv.help/hc/zh-cn/articles/235598627) · [关注可见性](https://www.pixiv.help/hc/zh-cn/articles/235596967) | 用户可在网页查看自己的关注，公开和匿名关系分开处理 | 周期导入受阻。需确认可读取的关系范围、分页和变更，关注变化不改本地订阅 |
| [关注新作](https://www.pixiv.help/hc/zh-cn/articles/60505548259993) | 网页可能混合多种关系及作品类型，受浏览设置影响 | 增量轮询受阻。需确认可用入口、去重边界与可回看范围 |

如有需要，维护者可通过[官方联系入口](https://www.pixiv.net/support.php)核实具体使用范围。实站结果按入口记录账号代号、实测日期、可见清单及失败样本。网页会话、会话隔离、真实元数据与原件传输分别验收，待核实项不向开发工单传递。

## 第三方候选

### Danbooru

- [帖子字段](https://danbooru.donmai.us/wiki_pages/api:posts)与[检索语法](https://danbooru.donmai.us/wiki_pages/help:cheatsheet)提供站内 `id`、可空的 `pixiv_id`、`source`、受可见性约束的 `md5` 以及尺寸。可按 `pixiv:`、`source:`、`md5:` 找线索。来源可缺失，作品 ID 和父子关系均不能确定页码。
- [API 说明](https://danbooru.donmai.us/wiki_pages/help:api)要求客户端标识自身及用户 ID，需要登录时使用用户名和本站 API Key。读请求短时上限每秒 10 次，长时间建议约每秒 1 次，同 IP 共享限额。尊重实际权限、限流响应及 429，不逐号扫描。
- **单次候选查询有文档依据，实测未做。** 本次读取[服务条款](https://danbooru.donmai.us/terms_of_service)返回 HTTP 403。接入前复核条款及文件保存条件，按站点建议先在 [Testbooru](https://testbooru.donmai.us/) 以合适的测试身份验证可见、受限与空结果。批量、周期检索和保存仍待确认。

### Gelbooru

- [API 说明](https://gelbooru.com/index.php?id=18780&page=wiki&s=view)列出帖子 `id`、`tags`、变化标识 `cid`，**`pid` 是查询分页**。[检索帮助](https://gelbooru.com/index.php?page=wiki&s=list&search=howto:search)支持按帖子 ID 和 `source:` 查来源，[速查表](https://gelbooru.com/index.php?page=wiki&s=list&search=howto:cheatsheet)列出 `md5:`。未确认独立 Pixiv ID、页码字段或返回字段总是齐全。
- API 文档列出每次默认 100 条，可能限流或要求本站 `user_id` 和 `api_key`，没有确认本项目可用的固定频率。[服务条款](https://gelbooru.com/tos.php)限定个人使用，禁止公共搜索引擎以外的自动检索或索引，另对使用 API 数据或直连资源的应用限制广告和付费墙。
- **单次程序查询和周期查询均受阻。** 先请站方明确 API 使用与自动检索限制如何适用于本客户端，以及可保存范围。确认后再用授权样本验证认证、来源缺失和限流。仅凭文档或持有密钥不启用。

两站均只提供候选。来源只到作品、页号缺失或证据冲突时保留未知页，交由用户关联，不默认第 0 页。MD5 仅供比对线索，取得有权保存的文件后再独立核实字节、SHA-256、页及版本。用户确认后另存第三方版本，不改写 Pixiv 原件状态。凭据按站点隔离，不上传本地图。

## 命名和分发

按 Q59 保留 **PixivCollector**。同一[商标指南](https://policies.pixiv.net/#brand)对包含 pixiv 的组合名称有明确限制。当前未取得该名称公开使用的确认。README、关于界面和发布资料应明确说明「PixivCollector 是独立第三方应用，由项目维护者开发和分发，与 pixiv 官方无隶属关系」，使用独立图标。

公开宣传或分发前，向权利方确认名称、程序图标、截图、说明及分发渠道，留存回复和适用版本。另行核对代码与随包依赖的许可证、站点接入条件及作品权利。声明、GPLv3 和一次成功访问均不能替代这些确认。
