#ifndef AQUARIUM_VIEW_H
#define AQUARIUM_VIEW_H

#include <lvgl.h>

/*
 * 屏幕上的“赛博鱼缸”动画。
 *
 * 独立于 LcdDisplay 实现：自己在 lv_layer_top() 上放一个全屏 canvas，
 * 软件渲染鱼群 / 水草 / 气泡，只在小范围脏区内刷新，语音链路不受影响。
 */
class AquariumView {
public:
    static AquariumView& GetInstance();

    // 初始化尺寸（LVGL 起来以后调用一次即可，重复调用无副作用）
    void Init(int width, int height);

    // 线程安全：内部自己拿 LVGL 锁，可以在 MCP 回调线程里直接调
    bool SetVisible(bool visible);
    bool Toggle();

    // 撒鱼食：count 粒（1~12）。鱼缸没开时会自动打开
    bool Feed(int count);

    // 鱼种数量（1~12）：语音“增加/减少鱼的品种”走这两个接口
    bool SetSpeciesCount(int count);
    int SpeciesCount() const { return species_count_; }

    bool IsVisible() const { return visible_; }
    int EatenCount() const { return eaten_; }

    static constexpr int kMaxFish = 12;

private:
    AquariumView() = default;
    ~AquariumView() = default;
    AquariumView(const AquariumView&) = delete;
    AquariumView& operator=(const AquariumView&) = delete;

    struct Sprite {
        int w = 0;
        int h = 0;
        uint16_t* px = nullptr;    // RGB565
        uint8_t* mask = nullptr;   // 0 = 透明
    };

    // 物种造型参数
    struct FishStyle {
        float body_rx = 0.28f;    // 身体横半径（相对宽度）
        float body_ry = 0.34f;    // 身体纵半径（相对高度）
        float tail_len = 0.28f;   // 尾根位置（相对宽度，越小尾巴越长）
        float tail_h = 0.38f;     // 尾鳍高度（相对高度）
        float dorsal = 0.70f;     // 背鳍高度倍数
        int stripes = 0;          // 竖条纹数量（0 = 无）
        bool spikes = false;      // 河豚刺
        bool jelly = false;       // 水母（无尾鳍，垂触须）
        bool lateral = false;     // 体侧横纹（霓虹灯鱼那种）
        uint16_t c_body = 0;
        uint16_t c_dark = 0;
        uint16_t c_belly = 0;
        uint16_t c_fin = 0;
        uint16_t c_stripe = 0;
    };

    struct Fish {
        Sprite spr;
        float x = 0, y = 0;      // 当前位置（左上角浮点）
        float vy = 0;            // 垂直偏移
        float vx = 1.0f;         // 水平速度（带符号）
        float base_y = 0;        // 游动中线
        float home_y = 0;        // 原始巡航高度
        float amp = 6;           // 上下摆动幅度
        float amp_base = 6;      // 物种基准摆幅
        float speed = 1.0f;      // 物种游速系数
        float phase = 0;         // 摆动相位
        float scale = 1.0f;      // 视觉缩放 = 个体大小，吃东西会长大
        bool flip = false;       // 是否水平翻转
        bool enabled = true;     // 当前鱼种是否在场
        int last_x = -9999, last_y = -9999;
        int last_w = 0, last_h = 0;
    };

    struct Food {
        float x = 0, y = 0;
        float vy = 0.5f;
        float phase = 0;
        bool active = false;
        int last_x = -9999, last_y = -9999;
    };

    struct Bubble {
        float x = 0, y = 0;
        float vy = 0.6f;
        float wobble = 0;
        int r = 1;
        bool active = false;
        int last_x = -9999, last_y = -9999;
    };

    // 必须在持有 LVGL 锁的前提下调用
    void EnsureCreated();
    void ApplyVisibleLocked(bool visible);
    void BuildResources();
    void BuildBackground();
    void BuildFish(Sprite* s, int w, int h, uint16_t body, uint16_t body_dark,
                   uint16_t belly, uint16_t fin);
    void BuildFishStyled(Sprite* s, int w, int h, const FishStyle& st);
    void ResetScene();

    void StepFrame();          // LVGL 任务上下文里执行
    void RestoreBg(int x0, int y0, int x1, int y1);
    void Blit(const Sprite& s, int dx, int dy, bool flip, float scale = 1.0f);
    void DrawBubble(int cx, int cy, int r);
    void DrawFood(int cx, int cy);
    void DropFoodLocked(int count);
    void UpdateTitleLocked();

    static void TimerCallback(lv_timer_t* timer);

    int w_ = 0;
    int h_ = 0;
    bool inited_ = false;
    bool created_ = false;
    bool visible_ = false;

    uint16_t* bg_ = nullptr;   // 静态背景（渐变、沙、水草、石头）
    uint16_t* fb_ = nullptr;   // 当前帧

    lv_obj_t* root_ = nullptr;
    lv_obj_t* canvas_ = nullptr;
    lv_obj_t* title_ = nullptr;
    lv_timer_t* timer_ = nullptr;

    Fish fish_[kMaxFish];
    Bubble bubbles_[14];
    Food food_[12];
    int eaten_ = 0;
    int species_count_ = 7;
    int frame_ = 0;

    void ApplySpeciesLocked();
    void SpawnFishLocked(Fish& f);
    void LoadSettings();
    void SaveSettings(int count);
};

#endif  // AQUARIUM_VIEW_H