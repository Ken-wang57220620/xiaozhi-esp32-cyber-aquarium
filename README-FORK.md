# 小智 AI · 赛博鱼缸（这个 fork 改了什么）

本仓库 fork 自 [78/xiaozhi-esp32](https://github.com/78/xiaozhi-esp32)，基线 **v2.2.6**（`49ac8a6`）。在官方固件上加了一个**语音可控的全屏鱼缸动画**，单块 ESP32-S3 跑，不需要第二块板。

默认分支就是 `cyber-aquarium`，clone 下来直接能编译。

## 效果

- 说「打开赛博鱼缸 / 看看鱼 / 开鱼缸」→ 全屏鱼缸
- 说「喂鱼 / 撒点鱼食 / 鱼饿了」→ 鱼食从顶部落下，鱼追着吃，**吃掉一粒长大一点**（上限 2.2 倍）
- 说「增加鱼的品种 / 多来几种鱼」「减少鱼的品种 / 鱼太多了」→ 当场加减，画面不整屏跳变
- 说「退出鱼缸 / 不看了」→ 回到小智默认表情
- **长按 BOOT 键 1 秒**也能开关（不依赖语音，方便调试）

画面：12 种鱼（7 种手绘 + 5 种随机配色体型）、上浮气泡、水草、沙底光柱，纯软件渲染，无图片素材。

## 硬件

- ESP32-S3，**必须有 PSRAM**（本工程 16MB Flash + 8MB PSRAM）
- 1.54 寸 ST7789 **240×240** 方屏，无触摸
- 板型 `bread-compact-wifi-lcd`（`CONFIG_BOARD_TYPE_BREAD_COMPACT_WIFI_LCD=y`）

## 编译烧录

```bash
git clone https://github.com/Ken-wang57220620/xiaozhi-esp32.git
cd xiaozhi-esp32
idf.py set-target esp32s3
idf.py build
idf.py -p COM3 flash monitor
```

ESP-IDF **v5.5.4**，LVGL 9.5。烧录偏移与官方一致（`0xd000` ota_data、`0x20000` xiaozhi.bin）。

## 改了哪些文件

- `main/display/aquarium.h` / `aquarium.cc` —— 新增，鱼缸本体（RGB565 双 PSRAM 帧缓冲 + 4×4 脏区网格 + 最近邻缩放）
- `main/CMakeLists.txt` —— SOURCES 加 `display/aquarium.cc`；支持仓库内自带表情集
- `main/boards/bread-compact-wifi-lcd/compact_wifi_board_lcd.cc` —— 长按 BOOT、`RestoreFace()`、5 个 MCP 工具、IP5306 引脚自动扫描
- `main/boards/bread-compact-wifi-lcd/config.h` —— 屏高 320 → **240**（实物是方屏，原值会留白带）
- `main/display/display.h`、`lcd_display.h/.cc` —— 极简眼睛模式、表情仅在说话时播放
- `main/application.cc` —— TTS 起止时开关表情动画
- `sdkconfig.defaults` —— 默认板型设为 `BREAD_COMPACT_WIFI_LCD`
- `scripts/build_default_assets.py` —— 改动仓库内表情 GIF 时触发重新打包

## 5 个语音工具（MCP）

`self.aquarium.set_state`（on/off）、`self.aquarium.get_state`、`self.aquarium.feed`（1~12 粒）、`self.aquarium.add_species`（1~5）、`self.aquarium.remove_species`（1~5）。

工具的描述里已经写好了触发语，模型靠这些判断该不该调，不用额外配置。

## 移植到别的板子

鱼缸本身和板型无关，只要改三处：把 `aquarium.cc/h` 放进 `main/display/`、在 `CMakeLists.txt` 的 SOURCES 加一行、在你自己板级的 `InitializeTools()` 里注册 5 个工具。详细代码见 [`docs/cyber-aquarium-integration.md`](docs/cyber-aquarium-integration.md)。

## 调参

都在 `main/display/aquarium.cc`：

- `kMaxFish = 12` 鱼种上限
- `lv_timer` 周期 `45ms`（改到 55~60ms 更省 CPU）
- 吃食长大 `f.scale += 0.06f`，上限 `2.2f`
- 鱼食直径约 5px
- 鱼种数量存 NVS（`Settings("aqua")`，键 `species`），重启保留

## 与官方同步

```bash
git remote add upstream https://github.com/78/xiaozhi-esp32.git
git fetch upstream
git rebase upstream/main
```

冲突主要在 `compact_wifi_board_lcd.cc`（这里多了约 170 行）。`main` 分支保持上游原样，没动过。

## 已知限制

- 这块屏没有触摸，喂食只能语音或长按 BOOT
- 5 种随机配色的鱼每次开机重新生成，外观不固定
- 帧率目标 22 fps，240×240 + 40MHz SPI 的带宽上限约 25 fps，鱼多时略降

## 许可

鱼缸模块 MIT；上游 [78/xiaozhi-esp32](https://github.com/78/xiaozhi-esp32) 同为 MIT，版权与署名保留。