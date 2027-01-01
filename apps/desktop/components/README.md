# PixivCollector 桌面组件库

`collector_widgets` 是主程序和预览工具共用的静态库，使用 Qt Widgets 和 Qt SVG。组件负责显示和交互，页面负责查询、文件操作、任务调度与保存设置。

## 查看组件

在仓库根目录使用项目的 Windows x64 构建环境执行以下命令。

```powershell
cmake --preset windows-x64
cmake --build --preset windows-x64 --target WidgetGallery
$gallery = '.\out\windows-x64\gallery\Release\WidgetGallery.exe'
& $gallery
```

[预览工具](../../../tools/WidgetGallery.cpp)只使用内存中的示例数据，不读写图库或用户配置。它按需构建，程序与运行库位于独立目录，不随客户端发布。

- 切换明暗主题、密度和 80%～150% 缩放，缩窄窗口观察工具栏换行和示例自动分列。
- 点击色块选择强调色，用“重置配色”恢复主题默认色。点击“界面动效”可关闭按钮反馈和开关滑动。
- 展开下拉框，用方向键移动高亮，观察已选值旁的勾号。按 Esc 收起列表，按 Tab 检查键盘焦点。
- 搜索“水原”，选中失败任务后可点“重试失败”。点“移除”可检查危险按钮与默认取消键。
- 在设置筛选框输入“瀑布流”或“过渡”，检查下拉选项和说明文字的匹配。清空输入会恢复全部设置。

可将整页组件保存为 PNG。PowerShell 中使用 `Start-Process -Wait` 等待截图完成。

```powershell
Start-Process $gallery -ArgumentList '-platform offscreen --snapshot out/light.png' -WindowStyle Hidden -Wait
Start-Process $gallery -ArgumentList '-platform offscreen --dark --width 480 --snapshot out/narrow.png' -WindowStyle Hidden -Wait
```

## 常用入口

| 组件 | 用途 | 使用示例 |
|---|---|---|
| [Theme](Theme.h) 与 [controls.qss](controls.qss) | 配色、字体、行高、图标、聚焦与禁用样式 | [主窗口外观适配](../Style.cpp) |
| [ControlStyle](ControlStyle.cpp) 与 [Motion](Motion.cpp) | 下拉菜单、复选框、单选框、开关、焦点和标签指示条 | [外观设置](../Preferences.cpp)、[图库概览](../Dashboard.cpp) |
| [Widgets](Widgets.h) | 文字、按钮、强调色选择、带异常提示的操作、搜索输入框 | [主窗口](../MainWindow.cpp) |
| [Views](Views.h) | 表格外观、只读整行预览、平铺列表 | [账号](../AccountDialog.cpp)、[动图](../Animations.cpp) |
| [Layouts](Layouts.h) | 双组工具栏、分段选项、指标、内容卡片和可筛选设置分组 | [阅读器](../Reader.cpp)、[首页](../Dashboard.cpp)、[设置](../Preferences.cpp) |
| [Feedback](Feedback.h) | 确认弹窗和自动消失的短通知 | [副本审核](../Review.cpp)、[整理](../Organize.cpp) |

## 接入页面

```cpp
#include "components/Layouts.h"
#include "components/Widgets.h"

void addHeader(QVBoxLayout *page, const std::function<void()> &reload)
{
    auto *bar = new Style::ToolRow;
    bar->leading->addWidget(Style::label("图库目录", Style::Text::Heading));
    bar->leading->addStretch();
    auto *refresh = Style::action(bar->trailing, "刷新", reload, Style::Button::Primary);
    refresh->setObjectName("refreshRoots");
    page->addWidget(bar);
}
```

- 工厂返回的控件加入布局后由 Qt 父控件管理。已有控件可调用 `Style::setRole` 更新外观。保留供快捷键和测试定位的 `objectName`。
- `Style::label` 默认按纯文本显示。只有受信任的固定文案需要链接时才显式切换为富文本。搜索框由页面连接查询和防抖逻辑。
- `setupTable` 保留已有编辑与选择规则。`setupPreview` 禁止直接编辑，默认整行单选，多选传入 `QAbstractItemView::ExtendedSelection`。`setupRows` 只用于平铺列表，保留下载任务的树形父子结构。
- `SettingsGroup::add` 将无文字的两态 `QCheckBox` 显示为开关。使用字段名称作为开关标题，点击标题也能切换。带文字或三态的复选框保留原有形式。
- `AccentButton` 使用无效 `QColor` 表示跟随主题。`applyTheme` 为强调色文字校正对比度，设置文件保留用户选择的 RGB 值。
- `SettingsGroup::filter` 匹配组名、字段名、说明和下拉选项，不搜索输入框的内容。`Segments` 使用从零开始的选项序号。
- `confirm` 默认选择“否”，可指定“取消”。危险操作通过 `Style::Button::Danger` 标示。需要核对文件、权限或影响范围时保留页面自己的核对步骤。
- 只在[桌面样式](../../../resources/themes/desktop.qss)中放页面专用规则。通用样式和图标由 CMake 编入组件库。更新后重新构建主程序并运行 `ctest --preset windows-x64 -R desktop`。
