# 用 Agent 操作 PixivCollector

先在桌面端打开一次目标图库。使用本机的 stdio 客户端启动 `PixivCollectorCLI.exe mcp serve`。服务与桌面程序共用配置，不开 HTTP 端口，也无需单独安装 Node.js 或 Python。请保留程序旁的 DLL 和插件。

## 连接

将示例路径替换成实际的 CLI 绝对路径。以下两种配置任选一种。

### Codex 的 config.toml

```toml
[mcp_servers.pixivcollector]
command = 'D:\CppProjects\PixivCollector\out\windows-x64\Release\PixivCollectorCLI.exe'
args = ["mcp", "serve"]
```

### 使用 mcpServers 的客户端

```json
{
  "mcpServers": {
    "pixivcollector": {
      "command": "D:/CppProjects/PixivCollector/out/windows-x64/Release/PixivCollectorCLI.exe",
      "args": ["mcp", "serve"]
    }
  }
}
```

默认读取程序旁的 `config/settings.json`。如需指定图库配置，可将参数换成 `["mcp", "serve", "--config", "D:/Gallery/config/settings.json"]`。服务启动时读取配置，切换图库后需重新连接。

**只读连接也能查看账号 UID、昵称、作品标题、收藏、评分和任务记录。** 只连接可信客户端。需要让 Agent 改动图库或联网执行任务时，才将启动参数改为 `["mcp", "serve", "--allow-write"]`。该选项对整条连接生效。客户端无法在调用时改配置或提升权限。

## 让 Agent 做什么

- “找出标签为猫、评分至少四星的作品，列出前十件的标题和 PID。”
- “看看哪些下载任务已暂停，还有多少页没处理。”
- “把 PID 12345 这件作品的本地评分设为 5，保留其他标记。”需要写权限。
- “使用当前账号为两件作品创建预览任务，先不下载原图。”需要写权限，账号需在桌面登录并设置默认归档位置。

### 默认开放的查询

| 工具 | 用途 |
|---|---|
| `library_status` | 查看登记目录、账号、下载任务和计划数量 |
| `root_list`、`account_list` | 找到目录编号、默认归档标记、账号 UID 和默认账号。登记过的账号可能已经过期 |
| `work_search` | 搜索本地作品，例如 `{"query":"tag:猫 rating:>=4","limit":10}`。省略条件按本地编号倒序列出 |
| `work_get` | 传搜索结果的本地 `id` 获取作品详情和 `revision`。按 Pixiv PID 查找时先用 `work_search` 的 `pid:12345` |
| `task_list`、`task_get`、`task_pages` | 查看任务列表、指定任务状态、分页选择及处理结果 |
| `plan_list` | 查看有效计划和画师订阅，包括暂停的计划 |

列表默认每页 20 条，`limit` 可设为 1 至 100。有 `nextOffset` 时将其作为下一次的 `offset`，保留原查询。作品检索跳过隐藏作品，不搜索私人备注和个人标签。工具不提供本地文件路径、Cookie、密码、授权令牌或任意 SQL。

### 开启写权限后增加的操作

| 工具 | 用途 |
|---|---|
| `work_update` | 指定 `id`、`if_revision` 和 `rating` 或 `favorite`。评分为 0 到 5，0 清除。`favorite` 为本地星标，不会修改 Pixiv 收藏 |
| `library_scan` | 用 `root_list` 的 `id` 扫描已登记目录，`full: true` 全量扫描 |
| `archive_verify`、`archive_pause` | 发起巡检，或请求暂停另一进程正在进行的扫描或巡检。结果中的 `findings` 为待核实数量 |
| `task_create` | 传 `uid`、`input`、`request_id`。每行一个 PID 或作品链接。可选 `mode` 为“预览”“仅建档”“直接下载”。`pattern` 设置相对命名模板，`sidecar` 和 `description` 分别控制 JSON 和 TXT。动图默认在 ZIP 内保存 `animation.json`，可用 `embedTimeline: false` 关闭。`ugoiraFormats` 可传 `["gif","mp4"]` 等不重复的格式数组，也支持 `webp`、`apng` 和 `webm`。新目录或模板首次下载需在桌面确认 |
| `task_run`、`task_pause`、`task_resume`、`task_cancel` | 按任务 `id` 执行、暂停、继续或取消。取消同时停止关联重评，保留已下载文件 |

修改前先读作品。例如 `work_get` 返回 `id=7`、`revision=2`，则 `work_update` 可传 `{"id":7,"if_revision":2,"rating":5}`。遇到修订冲突先重读，再核对用户意图。创建下载的示例参数如下。

```json
{"uid":"123","input":"12345\n67890,0","mode":"预览","request_id":"preview-001"}
```

写入重试应使用相同参数和相同 `request_id`。创建任务必须指定该编号，其他写操作省略时自动生成。编号限 1 至 100 个英文字母、数字、点、短横线或下划线。不同操作使用不同编号。返回 `operationId` 时先查原操作，避免重复创建。预览由用户在桌面「下载管理」勾选后确认。新增目录、账号登录、删除文件仍由桌面端处理。

## 运行行为

- 服务按行读写 UTF-8 JSON-RPC 2.0，每条请求最多 4 MiB。协商版本为 `2025-11-25` 或 `2025-06-18`。先发 `initialize` 和 `notifications/initialized`，支持 `ping`、工具发现与调用、资源和资源模板。请以当前连接的 `tools/list` 为准。
- 资源包括 `pixivcollector://library`、`pixivcollector://roots`、`pixivcollector://works`、`pixivcollector://tasks`、`pixivcollector://plans`。单项模板为 `pixivcollector://works/{id}` 和 `pixivcollector://tasks/{id}`。
- 查询使用只读数据库连接。写入复用本机命令通道，桌面端持锁时由它执行。服务串行处理请求，独立执行下载、扫描和校验可能长时间等待。大批量任务建议先打开桌面端。客户端超时后操作可能仍在进行。
- 工具同时返回文本和 `structuredContent`。命令返回非零 `code` 时标记 `isError`，其中 3 也可能代表任务已保留，正在等待登录或预览确认。检查 `message`、`operationId` 和 [CLI 返回码](ARCHITECTURE.md#cli-约定)。通知无回执，关闭标准输入后服务在当前请求结束时退出。
