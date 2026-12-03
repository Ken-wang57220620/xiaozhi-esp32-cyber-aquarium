# 手工集成（不打补丁时）

基于 xiaozhi-esp32 **v2.2.6**。共 4 处改动，10 分钟能改完。

## 1. 放源码

把 `src/aquarium.h`、`src/aquarium.cc` 拷到 `main/display/` 下。

## 2. 加进编译

`main/CMakeLists.txt` 的 `set(SOURCES ...)` 里，在 `"display/lcd_display.cc"` 后面加一行：

```cmake
            "display/aquarium.cc"
```

`INCLUDE_DIRS` 已包含 `display`，不用再加路径。

## 3. 板级接线

`main/boards/bread-compact-wifi-lcd/compact_wifi_board_lcd.cc`：

**头文件**

```cpp
#include "display/aquarium.h"
```

**长按 BOOT 开关鱼缸** —— `InitializeButtons()` 里 `boot_button_.OnPressDown` 之后：

```cpp
        boot_button_.OnLongPress([this]() {
            AquariumView::GetInstance().Toggle();
            if (!AquariumView::GetInstance().IsVisible()) {
                RestoreFace();
            }
        });
```

**退出后回到表情** —— 加一个成员函数：

```cpp
    void RestoreFace() {
        if (display_ != nullptr) {
            display_->SetEmotion("neutral");
        }
    }
```

> 必须放在 `SetVisible()` 外面调，否则会和 LVGL 锁重入打架。

**注册 MCP 工具** —— 在 `InitializeTools()` 开头先初始化一次尺寸，再加 5 个工具：

```cpp
    void InitializeTools() {
        static LampController lamp(LAMP_GPIO);

        AquariumView::GetInstance().Init(DISPLAY_WIDTH, DISPLAY_HEIGHT);

        McpServer::GetInstance().AddTool(
            "self.aquarium.set_state",
            "打开或关闭屏幕上的赛博鱼缸动画。用户说“打开赛博鱼缸”“看看鱼”“开鱼缸”“来点鱼”时 state 传 on；"
            "用户说“关闭赛博鱼缸”“退出鱼缸”“关掉鱼”“不看了”时 state 传 off。",
            PropertyList({Property("state", kPropertyTypeString)}),
            [this](const PropertyList& properties) -> ReturnValue {
                std::string state = properties["state"].value<std::string>();
                bool on = (state == "on" || state == "ON" || state == "open" ||
                           state == "true" || state == "1" || state == "开");
                if (!AquariumView::GetInstance().SetVisible(on)) {
                    return std::string("error: aquarium not available");
                }
                if (!on) {
                    RestoreFace();
                }
                return std::string(on ? "cyber aquarium opened" : "cyber aquarium closed");
            });

        McpServer::GetInstance().AddTool(
            "self.aquarium.get_state",
            "查询屏幕上的赛博鱼缸当前状态：是否打开、当前有几种鱼、已吃掉多少鱼食。",
            PropertyList(),
            [](const PropertyList&) -> ReturnValue {
                auto& aq = AquariumView::GetInstance();
                std::string s = aq.IsVisible() ? "on" : "off";
                s += ", species=" + std::to_string(aq.SpeciesCount());
                s += ", eaten=" + std::to_string(aq.EatenCount());
                return s;
            });

        McpServer::GetInstance().AddTool(
            "self.aquarium.add_species",
            "给赛博鱼缸增加鱼的品种（鱼种越多画面里鱼越多）。用户说“增加鱼的品种”“多来几种鱼”"
            "“再加点鱼”“鱼太少了”时调用；count 默认 1，范围 1~5。",
            PropertyList({Property("count", kPropertyTypeInteger, 1, 1, 5)}),
            [](const PropertyList& properties) -> ReturnValue {
                int add = properties["count"].value<int>();
                auto& aq = AquariumView::GetInstance();
                aq.SetSpeciesCount(aq.SpeciesCount() + add);
                return std::string("species=") + std::to_string(aq.SpeciesCount());
            });

        McpServer::GetInstance().AddTool(
            "self.aquarium.remove_species",
            "减少赛博鱼缸里的鱼的品种。用户说“减少鱼的品种”“少点鱼”“鱼太多了”“去掉几种鱼”时调用；"
            "count 默认 1，范围 1~5，最少保留 1 种。",
            PropertyList({Property("count", kPropertyTypeInteger, 1, 1, 5)}),
            [](const PropertyList& properties) -> ReturnValue {
                int sub = properties["count"].value<int>();
                auto& aq = AquariumView::GetInstance();
                aq.SetSpeciesCount(aq.SpeciesCount() - sub);
                return std::string("species=") + std::to_string(aq.SpeciesCount());
            });

        McpServer::GetInstance().AddTool(
            "self.aquarium.feed",
            "给屏幕上的赛博鱼缸撒鱼食，鱼会自动游过来吃。用户说“喂鱼”“撒点鱼食”“给鱼喂点吃的”"
            "“鱼饿了”“投喂”时调用；count 为撒下的粒数，默认 3，范围 1~12。",
            PropertyList({Property("count", kPropertyTypeInteger, 3, 1, 12)}),
            [](const PropertyList& properties) -> ReturnValue {
                int count = properties["count"].value<int>();
                if (!AquariumView::GetInstance().Feed(count)) {
                    return std::string("error: feed failed");
                }
                return std::string("dropped ") + std::to_string(count) + " pellets";
            });
    }
```

工具名、描述、参数范围照抄即可，模型就是靠这些描述判断该不该调。

## 4. 屏幕高度改对

`main/boards/bread-compact-wifi-lcd/config.h`：

```c
#ifdef CONFIG_LCD_ST7789_240X320
#define LCD_TYPE_ST7789_SERIAL
#define DISPLAY_WIDTH   240
#define DISPLAY_HEIGHT  240   // 实物 240x240，原来是 320
```

## 验证

烧录后串口应出现：

```
I (419) Aquarium: AquariumView ready: 240x240
MCP: Add tool: self.aquarium.set_state      (共 5 条)
WifiStation: Got IP: ...
StateMachine: State: activating -> idle
```

然后说「小智，打开赛博鱼缸」，或长按 BOOT 1 秒。

## 常见坑

- **编译报 `lv_canvas_set_buffer` 找不到**：`sdkconfig` 里 `CONFIG_LV_USE_CANVAS=y`、`CONFIG_LV_COLOR_DEPTH_16=y` 要开
- **画面全黑**：PSRAM 没开（`CONFIG_SPIRAM=y`），`heap_caps_malloc(MALLOC_CAP_SPIRAM)` 返回空
- **顶部白带 / 画面错位**：`DISPLAY_HEIGHT` 还是 320
- **喊了没反应**：串口看有没有 5 条 `Add tool`，没有就是 `InitializeTools()` 没进去
- **退出鱼缸后黑屏不显示表情**：`RestoreFace()` 漏了，或者调在了 `SetVisible()` 内部