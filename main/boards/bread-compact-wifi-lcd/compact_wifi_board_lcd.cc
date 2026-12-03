#include "wifi_board.h"
#include "codecs/no_audio_codec.h"
#include "display/lcd_display.h"
#include "system_reset.h"
#include "application.h"
#include "button.h"
#include "config.h"
#include "mcp_server.h"
#include "lamp_controller.h"
#include "led/single_led.h"
#include "display/aquarium.h"

#include <esp_log.h>
#include <driver/i2c_master.h>
#include <esp_lcd_panel_vendor.h>
#include <esp_lcd_panel_io.h>
#include <esp_lcd_panel_ops.h>
#include <driver/spi_common.h>

#if defined(LCD_TYPE_ILI9341_SERIAL)
#include "esp_lcd_ili9341.h"
#endif

#if defined(LCD_TYPE_GC9A01_SERIAL)
#include "esp_lcd_gc9a01.h"
static const gc9a01_lcd_init_cmd_t gc9107_lcd_init_cmds[] = {
    //  {cmd, { data }, data_size, delay_ms}
    {0xfe, (uint8_t[]){0x00}, 0, 0},
    {0xef, (uint8_t[]){0x00}, 0, 0},
    {0xb0, (uint8_t[]){0xc0}, 1, 0},
    {0xb1, (uint8_t[]){0x80}, 1, 0},
    {0xb2, (uint8_t[]){0x27}, 1, 0},
    {0xb3, (uint8_t[]){0x13}, 1, 0},
    {0xb6, (uint8_t[]){0x19}, 1, 0},
    {0xb7, (uint8_t[]){0x05}, 1, 0},
    {0xac, (uint8_t[]){0xc8}, 1, 0},
    {0xab, (uint8_t[]){0x0f}, 1, 0},
    {0x3a, (uint8_t[]){0x05}, 1, 0},
    {0xb4, (uint8_t[]){0x04}, 1, 0},
    {0xa8, (uint8_t[]){0x08}, 1, 0},
    {0xb8, (uint8_t[]){0x08}, 1, 0},
    {0xea, (uint8_t[]){0x02}, 1, 0},
    {0xe8, (uint8_t[]){0x2A}, 1, 0},
    {0xe9, (uint8_t[]){0x47}, 1, 0},
    {0xe7, (uint8_t[]){0x5f}, 1, 0},
    {0xc6, (uint8_t[]){0x21}, 1, 0},
    {0xc7, (uint8_t[]){0x15}, 1, 0},
    {0xf0,
    (uint8_t[]){0x1D, 0x38, 0x09, 0x4D, 0x92, 0x2F, 0x35, 0x52, 0x1E, 0x0C,
                0x04, 0x12, 0x14, 0x1f},
    14, 0},
    {0xf1,
    (uint8_t[]){0x16, 0x40, 0x1C, 0x54, 0xA9, 0x2D, 0x2E, 0x56, 0x10, 0x0D,
                0x0C, 0x1A, 0x14, 0x1E},
    14, 0},
    {0xf4, (uint8_t[]){0x00, 0x00, 0xFF}, 3, 0},
    {0xba, (uint8_t[]){0xFF, 0xFF}, 2, 0},
};
#endif
 
#define TAG "CompactWifiBoardLCD"

/* ---------------- IP5306 电源管理芯片（I2C 0x75） ---------------- */
/* 这块板子的 IP5306 到底接在哪两个脚没有官方文档，这里开机自动扫描空闲引脚，
   命中 0x75 就一直用它；扫不到则视为没有电池，状态栏不显示电量。 */
#define IP5306_ADDR 0x75
static i2c_master_bus_handle_t s_ip_bus = nullptr;
static i2c_master_dev_handle_t s_ip_dev = nullptr;

static bool Ip5306ReadReg(uint8_t reg, uint8_t* value) {
    if (s_ip_dev == nullptr) {
        return false;
    }
    uint8_t buf = reg;
    return i2c_master_transmit_receive(s_ip_dev, &buf, 1, value, 1, 50) == ESP_OK;
}

static bool ProbeIp5306() {
    // 排除音频(4,5,6,7,15,16)、屏幕(21,40,41,42,45,47)、LED(48)、BOOT(0)、灯(18)、USB(19,20)、UART(43,44)、八线PSRAM(33-37)
    static const gpio_num_t kCandidates[] = {
        GPIO_NUM_1, GPIO_NUM_2, GPIO_NUM_3, GPIO_NUM_8, GPIO_NUM_9, GPIO_NUM_10,
        GPIO_NUM_11, GPIO_NUM_12, GPIO_NUM_13, GPIO_NUM_14, GPIO_NUM_17,
        GPIO_NUM_38, GPIO_NUM_39,
    };
    const int n = sizeof(kCandidates) / sizeof(kCandidates[0]);
    for (int i = 0; i < n; i++) {
        for (int j = 0; j < n; j++) {
            if (i == j) {
                continue;
            }
            i2c_master_bus_config_t bus_cfg = {};
            bus_cfg.i2c_port = I2C_NUM_0;
            bus_cfg.sda_io_num = kCandidates[i];
            bus_cfg.scl_io_num = kCandidates[j];
            bus_cfg.clk_source = I2C_CLK_SRC_DEFAULT;
            bus_cfg.glitch_ignore_cnt = 7;
            bus_cfg.intr_priority = 0;
            bus_cfg.flags.enable_internal_pullup = true;
            i2c_master_bus_handle_t bus = nullptr;
            if (i2c_new_master_bus(&bus_cfg, &bus) != ESP_OK) {
                continue;
            }
            if (i2c_master_probe(bus, IP5306_ADDR, 10) == ESP_OK) {
                i2c_device_config_t dev_cfg = {};
                dev_cfg.dev_addr_length = I2C_ADDR_BIT_LEN_7;
                dev_cfg.device_address = IP5306_ADDR;
                dev_cfg.scl_speed_hz = 100000;
                if (i2c_master_bus_add_device(bus, &dev_cfg, &s_ip_dev) == ESP_OK) {
                    s_ip_bus = bus;
                    ESP_LOGW(TAG, "IP5306 found: SDA=GPIO%d SCL=GPIO%d", (int)kCandidates[i], (int)kCandidates[j]);
                    return true;
                }
                ESP_LOGW(TAG, "IP5306 found on SDA=GPIO%d SCL=GPIO%d but add_device failed", (int)kCandidates[i], (int)kCandidates[j]);
            }
            i2c_del_master_bus(bus);
        }
    }
    ESP_LOGW(TAG, "IP5306 not found on any free pin pair, battery icon disabled");
    return false;
}


class CompactWifiBoardLCD : public WifiBoard {
private:
 
    Button boot_button_;
    LcdDisplay* display_;
    bool ip5306_ready_ = false;

    void InitializeSpi() {
        spi_bus_config_t buscfg = {};
        buscfg.mosi_io_num = DISPLAY_MOSI_PIN;
        buscfg.miso_io_num = GPIO_NUM_NC;
        buscfg.sclk_io_num = DISPLAY_CLK_PIN;
        buscfg.quadwp_io_num = GPIO_NUM_NC;
        buscfg.quadhd_io_num = GPIO_NUM_NC;
        buscfg.max_transfer_sz = DISPLAY_WIDTH * DISPLAY_HEIGHT * sizeof(uint16_t);
        ESP_ERROR_CHECK(spi_bus_initialize(SPI3_HOST, &buscfg, SPI_DMA_CH_AUTO));
    }

    void InitializeLcdDisplay() {
        esp_lcd_panel_io_handle_t panel_io = nullptr;
        esp_lcd_panel_handle_t panel = nullptr;
        // 液晶屏控制IO初始化
        ESP_LOGD(TAG, "Install panel IO");
        esp_lcd_panel_io_spi_config_t io_config = {};
        io_config.cs_gpio_num = DISPLAY_CS_PIN;
        io_config.dc_gpio_num = DISPLAY_DC_PIN;
        io_config.spi_mode = DISPLAY_SPI_MODE;
        io_config.pclk_hz = 40 * 1000 * 1000;
        io_config.trans_queue_depth = 10;
        io_config.lcd_cmd_bits = 8;
        io_config.lcd_param_bits = 8;
        ESP_ERROR_CHECK(esp_lcd_new_panel_io_spi(SPI3_HOST, &io_config, &panel_io));

        // 初始化液晶屏驱动芯片
        ESP_LOGD(TAG, "Install LCD driver");
        esp_lcd_panel_dev_config_t panel_config = {};
        panel_config.reset_gpio_num = DISPLAY_RST_PIN;
        panel_config.rgb_ele_order = DISPLAY_RGB_ORDER;
        panel_config.bits_per_pixel = 16;
#if defined(LCD_TYPE_ILI9341_SERIAL)
        ESP_ERROR_CHECK(esp_lcd_new_panel_ili9341(panel_io, &panel_config, &panel));
#elif defined(LCD_TYPE_GC9A01_SERIAL)
        ESP_ERROR_CHECK(esp_lcd_new_panel_gc9a01(panel_io, &panel_config, &panel));
        gc9a01_vendor_config_t gc9107_vendor_config = {
            .init_cmds = gc9107_lcd_init_cmds,
            .init_cmds_size = sizeof(gc9107_lcd_init_cmds) / sizeof(gc9a01_lcd_init_cmd_t),
        };        
#else
        ESP_ERROR_CHECK(esp_lcd_new_panel_st7789(panel_io, &panel_config, &panel));
#endif
        
        esp_lcd_panel_reset(panel);

        esp_lcd_panel_init(panel);
        esp_lcd_panel_invert_color(panel, DISPLAY_INVERT_COLOR);
        esp_lcd_panel_swap_xy(panel, DISPLAY_SWAP_XY);
        esp_lcd_panel_mirror(panel, DISPLAY_MIRROR_X, DISPLAY_MIRROR_Y);
#ifdef  LCD_TYPE_GC9A01_SERIAL
        panel_config.vendor_config = &gc9107_vendor_config;
#endif
        display_ = new SpiLcdDisplay(panel_io, panel,
                                    DISPLAY_WIDTH, DISPLAY_HEIGHT, DISPLAY_OFFSET_X, DISPLAY_OFFSET_Y, DISPLAY_MIRROR_X, DISPLAY_MIRROR_Y, DISPLAY_SWAP_XY);
        // 极简模式：全黑屏，只显示白色眼睛表情（右上角保留电量图标）
        display_->SetEyesOnly(true);
        display_->SetHideSubtitle(true);
    }

    void InitializeButtons() {
        boot_button_.OnClick([this]() {
            auto& app = Application::GetInstance();
            if (app.GetDeviceState() == kDeviceStateStarting) {
                EnterWifiConfigMode();
                return;
            }
            app.ToggleChatState();
        });
        // 长按 BOOT：开关赛博鱼缸（不依赖语音，方便测试）
        boot_button_.OnLongPress([this]() {
            AquariumView::GetInstance().Toggle();
            if (!AquariumView::GetInstance().IsVisible()) {
                RestoreFace();   // 退出鱼缸 -> 回到小智默认表情
            }
        });
    }

    // 退出鱼缸后回到小智的默认表情（这块板是极简模式，即那双眼睛）
    void RestoreFace() {
        if (display_ != nullptr) {
            display_->SetEmotion("neutral");
        }
    }

    // 物联网初始化，添加对 AI 可见设备
    void InitializeTools() {
        static LampController lamp(LAMP_GPIO);

        // 赛博鱼缸：全屏动画，语音/MCP 可开关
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
                    RestoreFace();   // 退出鱼缸 -> 回到小智默认表情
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

    void InitializeBattery() {
        ip5306_ready_ = ProbeIp5306();
    }

public:
    CompactWifiBoardLCD() :
        boot_button_(BOOT_BUTTON_GPIO) {
        InitializeSpi();
        InitializeLcdDisplay();
        InitializeButtons();
        InitializeTools();
        InitializeBattery();
        if (DISPLAY_BACKLIGHT_PIN != GPIO_NUM_NC) {
            GetBacklight()->RestoreBrightness();
        }
        
    }

    virtual Led* GetLed() override {
        static SingleLed led(BUILTIN_LED_GPIO);
        return &led;
    }

    virtual AudioCodec* GetAudioCodec() override {
#ifdef AUDIO_I2S_METHOD_SIMPLEX
        static NoAudioCodecSimplex audio_codec(AUDIO_INPUT_SAMPLE_RATE, AUDIO_OUTPUT_SAMPLE_RATE,
            AUDIO_I2S_SPK_GPIO_BCLK, AUDIO_I2S_SPK_GPIO_LRCK, AUDIO_I2S_SPK_GPIO_DOUT, AUDIO_I2S_MIC_GPIO_SCK, AUDIO_I2S_MIC_GPIO_WS, AUDIO_I2S_MIC_GPIO_DIN);
#else
        static NoAudioCodecDuplex audio_codec(AUDIO_INPUT_SAMPLE_RATE, AUDIO_OUTPUT_SAMPLE_RATE,
            AUDIO_I2S_GPIO_BCLK, AUDIO_I2S_GPIO_WS, AUDIO_I2S_GPIO_DOUT, AUDIO_I2S_GPIO_DIN);
#endif
        return &audio_codec;
    }

    virtual Display* GetDisplay() override {
        return display_;
    }

    virtual bool GetBatteryLevel(int& level, bool& charging, bool& discharging) override {
        if (!ip5306_ready_) {
            // 这块板的 IP5306 没有把 I2C 接到 MCU，读不到真实电量，
            // 直接不显示电量图标，避免给用户一个假的满电数值
            return false;
        }
        uint8_t reg78 = 0, reg70 = 0;
        if (!Ip5306ReadReg(0x78, &reg78)) {
            return false;
        }
        Ip5306ReadReg(0x70, &reg70);
        static const int kLevels[] = {0, 25, 50, 75};
        int leds = (reg78 >> 5) & 0x03;                 // 0x78 高两位 = 电量格数
        bool charge_on = (reg70 & 0x08) != 0;           // bit3 充电中
        bool charge_full = (reg70 & 0x04) != 0;         // bit2 充满
        level = charge_full ? 100 : kLevels[leds];
        charging = charge_on || charge_full;
        discharging = !charging;
        return true;
    }

    virtual Backlight* GetBacklight() override {
        if (DISPLAY_BACKLIGHT_PIN != GPIO_NUM_NC) {
            static PwmBacklight backlight(DISPLAY_BACKLIGHT_PIN, DISPLAY_BACKLIGHT_OUTPUT_INVERT);
            return &backlight;
        }
        return nullptr;
    }
};

DECLARE_BOARD(CompactWifiBoardLCD);
