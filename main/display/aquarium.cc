#include "aquarium.h"

#include <esp_heap_caps.h>
#include <esp_log.h>
#include <esp_random.h>
#include <esp_timer.h>
#include <esp_lvgl_port.h>

#include <cmath>
#include <cstring>

#include "settings.h"

static const char* TAG = "Aquarium";

/* ---------------- 颜色与绘图小工具 ---------------- */

static inline uint16_t RGB565(uint8_t r, uint8_t g, uint8_t b) {
    return (uint16_t)(((uint16_t)(r & 0xF8) << 8) | ((uint16_t)(g & 0xFC) << 3) | (uint16_t)(b >> 3));
}

static inline uint16_t Mix565(uint16_t a, uint16_t b, float t) {
    int ar = (a >> 11) & 0x1F, ag = (a >> 5) & 0x3F, ab = a & 0x1F;
    int br = (b >> 11) & 0x1F, bg = (b >> 5) & 0x3F, bb = b & 0x1F;
    int r = (int)(ar + (br - ar) * t);
    int g = (int)(ag + (bg - ag) * t);
    int bl = (int)(ab + (bb - ab) * t);
    return (uint16_t)((r << 11) | (g << 5) | bl);
}

// HSV -> RGB565，用于随机鱼种的配色
static uint16_t HSV565(float h, float s, float v) {
    h = fmodf(h, 360.0f);
    if (h < 0) h += 360.0f;
    float c = v * s;
    float hp = h / 60.0f;
    float x = c * (1.0f - fabsf(fmodf(hp, 2.0f) - 1.0f));
    float r = 0, g = 0, b = 0;
    if (hp < 1)      { r = c; g = x; }
    else if (hp < 2) { r = x; g = c; }
    else if (hp < 3) { g = c; b = x; }
    else if (hp < 4) { g = x; b = c; }
    else if (hp < 5) { r = x; b = c; }
    else             { r = c; b = x; }
    float m = v - c;
    return RGB565((uint8_t)((r + m) * 255.0f), (uint8_t)((g + m) * 255.0f), (uint8_t)((b + m) * 255.0f));
}

static void PutPixel(uint16_t* buf, int w, int h, int x, int y, uint16_t c) {
    if (x < 0 || y < 0 || x >= w || y >= h) {
        return;
    }
    buf[y * w + x] = c;
}

static void FillEllipse(uint16_t* buf, int w, int h, float cx, float cy, float rx, float ry, uint16_t c) {
    int x0 = (int)floorf(cx - rx), x1 = (int)ceilf(cx + rx);
    int y0 = (int)floorf(cy - ry), y1 = (int)ceilf(cy + ry);
    for (int y = y0; y <= y1; y++) {
        for (int x = x0; x <= x1; x++) {
            float dx = (x + 0.5f - cx) / rx;
            float dy = (y + 0.5f - cy) / ry;
            if (dx * dx + dy * dy <= 1.0f) {
                PutPixel(buf, w, h, x, y, c);
            }
        }
    }
}

static void FillCircle(uint16_t* buf, int w, int h, float cx, float cy, float r, uint16_t c) {
    FillEllipse(buf, w, h, cx, cy, r, r, c);
}

static inline bool PointInTri(float px, float py, float ax, float ay, float bx, float by, float cx, float cy) {
    float d1 = (px - bx) * (ay - by) - (ax - bx) * (py - by);
    float d2 = (px - cx) * (by - cy) - (bx - cx) * (py - cy);
    float d3 = (px - ax) * (cy - ay) - (cx - ax) * (py - ay);
    bool has_neg = (d1 < 0) || (d2 < 0) || (d3 < 0);
    bool has_pos = (d1 > 0) || (d2 > 0) || (d3 > 0);
    return !(has_neg && has_pos);
}

/* ---------------- 单例 ---------------- */

AquariumView& AquariumView::GetInstance() {
    static AquariumView instance;
    return instance;
}

void AquariumView::Init(int width, int height) {
    if (inited_) {
        return;
    }
    w_ = width > 0 ? width : 240;
    h_ = height > 0 ? height : 240;
    inited_ = true;
    ESP_LOGI(TAG, "AquariumView ready: %dx%d", w_, h_);
}

/* ---------------- 资源构建 ---------------- */

void AquariumView::BuildFish(Sprite* s, int w, int h, uint16_t body, uint16_t body_dark,
                             uint16_t belly, uint16_t fin) {
    FishStyle st;
    st.c_body = body;
    st.c_dark = body_dark;
    st.c_belly = belly;
    st.c_fin = fin;
    st.c_stripe = belly;
    BuildFishStyled(s, w, h, st);
}

void AquariumView::BuildFishStyled(Sprite* s, int w, int h, const FishStyle& st) {
    s->w = w;
    s->h = h;
    const size_t n = (size_t)w * (size_t)h;
    s->px = (uint16_t*)heap_caps_malloc(n * sizeof(uint16_t), MALLOC_CAP_SPIRAM);
    s->mask = (uint8_t*)heap_caps_malloc(n, MALLOC_CAP_SPIRAM);
    if (s->px == nullptr || s->mask == nullptr) {
        ESP_LOGE(TAG, "fish sprite alloc failed");
        return;
    }
    memset(s->mask, 0, n);

    const float cy = h * 0.50f;
    const float rx = w * st.body_rx;
    const float ry = h * st.body_ry;
    const float cx = (st.jelly ? w * 0.50f : w * 0.62f);

    // 尾鳍（朝左展开）
    const float tx0 = w * st.tail_len, ty0 = h * 0.50f;
    const float tx1 = w * 0.02f, ty1 = h * (0.5f - st.tail_h);
    const float tx2 = w * 0.02f, ty2 = h * (0.5f + st.tail_h);

    // 背鳍 / 臀鳍
    const float fx0 = cx - rx * 0.55f, fy0 = cy - ry * 0.75f;
    const float fx1 = cx + rx * 0.05f, fy1 = cy - ry * (1.0f + st.dorsal);
    const float fx2 = cx + rx * 0.50f, fy2 = cy - ry * 0.65f;
    const float vx0 = cx - rx * 0.50f, vy0 = cy + ry * 0.70f;
    const float vx1 = cx + rx * 0.05f, vy1 = cy + ry * (1.0f + st.dorsal * 0.45f);
    const float vx2 = cx + rx * 0.45f, vy2 = cy + ry * 0.62f;

    // 眼睛
    const float ex = cx + rx * 0.50f, ey = cy - ry * 0.22f;
    const float er = (w >= 26) ? 2.3f : 1.6f;

    // 竖条纹的列宽
    const float stripe_w = (st.stripes > 0) ? (2.0f + w * 0.03f) : 0.0f;

    for (int y = 0; y < h; y++) {
        for (int x = 0; x < w; x++) {
            float px = x + 0.5f, py = y + 0.5f;
            uint16_t c = 0;
            bool opaque = false;

            if (st.jelly) {
                // 伞盖：上半椭圆 + 平底
                float dxj = (px - cx) / rx;
                float dyj = (py - (cy - ry * 0.25f)) / (ry * 1.05f);
                float dj = dxj * dxj + dyj * dyj;
                if (dj <= 1.0f && py < cy + ry * 0.55f) {
                    c = (dj > 0.72f) ? st.c_dark : (py < cy - ry * 0.35f ? st.c_belly : st.c_body);
                    opaque = true;
                }
                // 触须：4 条正弦垂线
                if (!opaque && py >= cy + ry * 0.45f && py < (float)h - 0.5f) {
                    float t = py - (cy + ry * 0.45f);
                    for (int k = 0; k < 4; k++) {
                        float bx = cx - rx * 0.62f + k * (rx * 1.24f / 3.0f);
                        float wx = bx + sinf(t * 0.18f + k * 1.3f) * 1.8f;
                        if (fabsf(px - wx) < 1.05f) {
                            c = st.c_fin;
                            opaque = true;
                            break;
                        }
                    }
                }
            } else {
                // 尾鳍 / 背鳍 / 臀鳍
                if (PointInTri(px, py, tx0, ty0, tx1, ty1, tx2, ty2) ||
                    PointInTri(px, py, fx0, fy0, fx1, fy1, fx2, fy2) ||
                    PointInTri(px, py, vx0, vy0, vx1, vy1, vx2, vy2)) {
                    c = st.c_fin;
                    opaque = true;
                }

                // 身体
                float dx = (px - cx) / rx;
                float dy = (py - cy) / ry;
                float d = dx * dx + dy * dy;
                if (d <= 1.0f) {
                    if (d > 0.82f) {
                        c = st.c_dark;          // 边缘压暗，替代描边
                    } else if (dy > 0.26f) {
                        c = st.c_belly;         // 腹部浅色
                    } else {
                        c = st.c_body;
                    }
                    // 竖条纹（小丑鱼那种）
                    if (st.stripes > 0 && d < 0.95f) {
                        float rel = (px - (cx - rx)) / (2.0f * rx);   // 0..1
                        for (int k = 0; k < st.stripes; k++) {
                            float center = 0.30f + k * (0.40f / (st.stripes > 1 ? (st.stripes - 1) : 1));
                            if (fabsf(rel - center) * (2.0f * rx) < stripe_w) {
                                c = st.c_stripe;
                            }
                        }
                    }
                    // 体侧横纹（霓虹灯鱼）
                    if (st.lateral && fabsf(dy) < 0.30f) {
                        c = st.c_stripe;
                    }
                    opaque = true;
                }

                // 河豚的刺
                if (st.spikes && d > 1.0f && d < 1.55f) {
                    float ang = atan2f(dy, dx);
                    float seg = fmodf(fabsf(ang) * 9.0f, 1.0f);
                    if (seg < 0.55f && d < 1.35f) {
                        c = st.c_dark;
                        opaque = true;
                    }
                }
            }

            // 眼睛（水母不给眼睛）
            if (!st.jelly) {
                float ed = (px - ex) * (px - ex) + (py - ey) * (py - ey);
                if (ed <= er * er) {
                    c = RGB565(245, 248, 252);
                    opaque = true;
                    float pd = (px - ex - 0.4f) * (px - ex - 0.4f) + (py - ey + 0.3f) * (py - ey + 0.3f);
                    if (pd <= (er * 0.55f) * (er * 0.55f)) {
                        c = RGB565(20, 22, 30);
                    }
                }
            }

            if (opaque) {
                s->px[y * w + x] = c;
                s->mask[y * w + x] = 1;
            }
        }
    }
}

void AquariumView::BuildBackground() {
    if (bg_ == nullptr) {
        return;
    }
    // 水体渐变：深蓝 -> 青蓝
    for (int y = 0; y < h_; y++) {
        float t = (float)y / (float)(h_ - 1);
        int r = (int)(6 + (10 - 6) * t);
        int g = (int)(24 + (66 - 24) * t);
        int b = (int)(48 + (92 - 48) * t);
        // 顶部光柱
        for (int x = 0; x < w_; x++) {
            float beam = 0.0f;
            const float beam_x[3] = {w_ * 0.20f, w_ * 0.52f, w_ * 0.82f};
            for (int k = 0; k < 3; k++) {
                float dist = fabsf(x - beam_x[k]);
                if (dist < w_ * 0.14f) {
                    beam += (1.0f - dist / (w_ * 0.14f)) * (1.0f - t) * 0.55f;
                }
            }
            int rr = r + (int)(beam * 26);
            int gg = g + (int)(beam * 46);
            int bb = b + (int)(beam * 40);
            if (rr > 255) rr = 255;
            if (gg > 255) gg = 255;
            if (bb > 255) bb = 255;
            bg_[y * w_ + x] = RGB565((uint8_t)rr, (uint8_t)gg, (uint8_t)bb);
        }
    }

    // 沙底
    for (int x = 0; x < w_; x++) {
        int sand_top = h_ - 34 + (int)(sinf(x * 0.055f) * 3.0f) + (int)(sinf(x * 0.019f + 1.2f) * 2.0f);
        for (int y = sand_top; y < h_; y++) {
            float t = (float)(y - sand_top) / (float)(h_ - sand_top);
            uint8_t r = (uint8_t)(198 - 70 * t);
            uint8_t g = (uint8_t)(170 - 62 * t);
            uint8_t b = (uint8_t)(116 - 46 * t);
            // 颗粒感
            int n = (int)((esp_random() % 13) - 6);
            int rr = r + n, gg = g + n, bb = b + n;
            if (rr < 0) rr = 0;
            if (gg < 0) gg = 0;
            if (bb < 0) bb = 0;
            if (rr > 255) rr = 255;
            if (gg > 255) gg = 255;
            if (bb > 255) bb = 255;
            bg_[y * w_ + x] = RGB565((uint8_t)rr, (uint8_t)gg, (uint8_t)bb);
        }
    }

    // 石头
    const uint16_t rock = RGB565(62, 72, 88);
    const uint16_t rock_hi = RGB565(88, 100, 118);
    FillEllipse(bg_, w_, h_, w_ * 0.55f, (float)(h_ - 30), 30, 9, rock);
    FillEllipse(bg_, w_, h_, w_ * 0.55f - 6, (float)(h_ - 33), 20, 5, rock_hi);
    FillEllipse(bg_, w_, h_, 34, (float)(h_ - 26), 17, 7, rock);
    FillEllipse(bg_, w_, h_, w_ - 30, (float)(h_ - 25), 14, 6, rock);

    // 海草（多簇）
    const uint16_t weed_a = RGB565(28, 132, 88);
    const uint16_t weed_b = RGB565(46, 168, 104);
    struct Blade { float x; float hgt; float thick; float amp; float phase; };
    const Blade blades[] = {
        {24, 62, 3.2f, 5.0f, 0.0f},  {33, 84, 3.6f, 6.5f, 1.1f},  {42, 54, 3.0f, 4.5f, 2.2f},
        {58, 70, 3.4f, 6.0f, 0.6f},  {67, 46, 2.8f, 4.0f, 1.7f},
        {176, 58, 3.2f, 5.5f, 0.9f}, {186, 78, 3.6f, 6.0f, 2.4f},  {196, 50, 3.0f, 4.5f, 0.2f},
        {212, 66, 3.2f, 5.0f, 1.5f}, {222, 44, 2.8f, 3.8f, 2.9f},
        {118, 40, 2.6f, 3.4f, 1.3f},
    };
    for (const auto& b : blades) {
        for (int t = 0; t < (int)b.hgt; t++) {
            float k = (float)t / b.hgt;
            float x = b.x + sinf(b.phase + t * 0.10f) * b.amp * k;
            float y = (float)(h_ - 26) - t;
            uint16_t c = (t % 7 < 3) ? weed_b : weed_a;
            FillCircle(bg_, w_, h_, x, y, b.thick * 0.5f, c);
        }
    }

    // 珊瑚枝
    const uint16_t coral = RGB565(212, 104, 148);
    const uint16_t coral_d = RGB565(168, 70, 112);
    struct Branch { float x, y, dx, len; };
    const Branch branches[] = {
        {146, (float)(h_ - 24), -0.35f, 34}, {152, (float)(h_ - 24), 0.25f, 28},
        {149, (float)(h_ - 24), 0.0f, 44},   {98, (float)(h_ - 22), 0.30f, 22},
        {102, (float)(h_ - 22), -0.30f, 18},
    };
    for (const auto& br : branches) {
        for (int t = 0; t < (int)br.len; t++) {
            float x = br.x + br.dx * t + sinf(t * 0.18f) * 1.6f;
            float y = br.y - t;
            FillCircle(bg_, w_, h_, x, y, 1.9f, (t % 6 < 3) ? coral : coral_d);
        }
    }
}

void AquariumView::BuildResources() {
    if (bg_ != nullptr) {
        return;
    }
    const size_t bytes = (size_t)w_ * (size_t)h_ * sizeof(uint16_t);
    bg_ = (uint16_t*)heap_caps_malloc(bytes, MALLOC_CAP_SPIRAM);
    fb_ = (uint16_t*)heap_caps_malloc(bytes, MALLOC_CAP_SPIRAM);
    if (bg_ == nullptr || fb_ == nullptr) {
        ESP_LOGE(TAG, "framebuffer alloc failed (%u bytes each)", (unsigned)bytes);
        return;
    }
    BuildBackground();

    LoadSettings();

    // 鱼群：7 个物种
    {
        FishStyle st;
        // 0 小丑鱼：橙底 + 三道白纹
        st.body_rx = 0.27f; st.body_ry = 0.33f; st.tail_len = 0.28f; st.tail_h = 0.34f; st.dorsal = 0.50f;
        st.stripes = 3;
        st.c_body = RGB565(242, 132, 52); st.c_dark = RGB565(184, 82, 30);
        st.c_belly = RGB565(255, 176, 104); st.c_fin = RGB565(232, 122, 56);
        st.c_stripe = RGB565(250, 250, 250);
        BuildFishStyled(&fish_[0].spr, 34, 20, st);
        fish_[0].amp_base = 5.0f; fish_[0].speed = 1.00f;
    }
    {
        FishStyle st;
        // 1 蓝吊：宝蓝身 + 黄尾
        st.body_rx = 0.30f; st.body_ry = 0.36f; st.tail_len = 0.30f; st.tail_h = 0.28f; st.dorsal = 0.55f;
        st.c_body = RGB565(52, 112, 220); st.c_dark = RGB565(30, 78, 168);
        st.c_belly = RGB565(96, 162, 240); st.c_fin = RGB565(250, 204, 66);
        st.c_stripe = st.c_belly;
        BuildFishStyled(&fish_[1].spr, 36, 20, st);
        fish_[1].amp_base = 5.0f; fish_[1].speed = 1.05f;
    }
    {
        FishStyle st;
        // 2 神仙鱼：高身、长背鳍臀鳍
        st.body_rx = 0.26f; st.body_ry = 0.42f; st.tail_len = 0.26f; st.tail_h = 0.30f; st.dorsal = 1.15f;
        st.c_body = RGB565(240, 222, 184); st.c_dark = RGB565(198, 170, 122);
        st.c_belly = RGB565(252, 246, 232); st.c_fin = RGB565(214, 226, 236);
        st.c_stripe = RGB565(120, 150, 170);
        st.stripes = 2;
        BuildFishStyled(&fish_[2].spr, 28, 26, st);
        fish_[2].amp_base = 6.0f; fish_[2].speed = 0.80f;
    }
    {
        FishStyle st;
        // 3 河豚：圆身 + 刺
        st.body_rx = 0.34f; st.body_ry = 0.40f; st.tail_len = 0.34f; st.tail_h = 0.20f; st.dorsal = 0.35f;
        st.spikes = true;
        st.c_body = RGB565(232, 216, 142); st.c_dark = RGB565(176, 154, 88);
        st.c_belly = RGB565(252, 246, 220); st.c_fin = RGB565(212, 192, 122);
        st.c_stripe = st.c_dark;
        BuildFishStyled(&fish_[3].spr, 26, 24, st);
        fish_[3].amp_base = 4.0f; fish_[3].speed = 0.60f;
    }
    {
        FishStyle st;
        // 4 霓虹灯鱼：细长 + 青色侧线
        st.body_rx = 0.30f; st.body_ry = 0.30f; st.tail_len = 0.26f; st.tail_h = 0.28f; st.dorsal = 0.40f;
        st.lateral = true;
        st.c_body = RGB565(150, 172, 194); st.c_dark = RGB565(108, 128, 152);
        st.c_belly = RGB565(206, 220, 236); st.c_fin = RGB565(176, 196, 214);
        st.c_stripe = RGB565(70, 240, 232);
        BuildFishStyled(&fish_[4].spr, 20, 12, st);
        fish_[4].amp_base = 4.0f; fish_[4].speed = 1.30f;
    }
    {
        FishStyle st;
        // 5 水母：紫色伞盖 + 四条触须
        st.jelly = true;
        st.body_rx = 0.38f; st.body_ry = 0.30f;
        st.c_body = RGB565(188, 148, 232); st.c_dark = RGB565(136, 96, 190);
        st.c_belly = RGB565(232, 206, 246); st.c_fin = RGB565(198, 168, 236);
        st.c_stripe = st.c_belly;
        BuildFishStyled(&fish_[5].spr, 24, 26, st);
        fish_[5].amp_base = 9.0f; fish_[5].speed = 0.45f;
    }
    {
        FishStyle st;
        // 6 红龙鱼：长条 + 宽尾
        st.body_rx = 0.34f; st.body_ry = 0.30f; st.tail_len = 0.30f; st.tail_h = 0.34f; st.dorsal = 0.50f;
        st.c_body = RGB565(220, 82, 70); st.c_dark = RGB565(168, 48, 44);
        st.c_belly = RGB565(242, 142, 122); st.c_fin = RGB565(200, 70, 60);
        st.c_stripe = st.c_belly;
        BuildFishStyled(&fish_[6].spr, 40, 16, st);
        fish_[6].amp_base = 5.0f; fish_[6].speed = 1.10f;
    }

    // 7~11：随机鱼种池，留给“增加鱼的品种”使用
    for (int i = 7; i < kMaxFish; i++) {
        FishStyle st;
        float hue = (float)(esp_random() % 360);
        int kind = (int)(esp_random() % 100);
        st.body_rx = 0.24f + (float)(esp_random() % 12) / 100.0f;
        st.body_ry = 0.28f + (float)(esp_random() % 15) / 100.0f;
        st.tail_len = 0.24f + (float)(esp_random() % 9) / 100.0f;
        st.tail_h = 0.24f + (float)(esp_random() % 14) / 100.0f;
        st.dorsal = 0.40f + (float)(esp_random() % 70) / 100.0f;
        st.c_body = HSV565(hue, 0.70f, 0.95f);
        st.c_dark = HSV565(hue, 0.85f, 0.62f);
        st.c_belly = HSV565(hue + 10.0f, 0.32f, 1.00f);
        st.c_fin = HSV565(hue + 35.0f, 0.62f, 0.92f);
        st.c_stripe = HSV565(hue + 180.0f, 0.28f, 1.00f);
        if (kind < 28) {
            st.stripes = 2 + (int)(esp_random() % 2);
        } else if (kind < 46) {
            st.lateral = true;
        } else if (kind < 58) {
            st.spikes = true;
        } else if (kind < 68) {
            st.jelly = true;
        }
        int fw = st.jelly ? 24 : (st.spikes ? 26 : (int)(20 + (esp_random() % 18)));
        int fh = st.jelly ? 26 : (int)(14 + (esp_random() % 13));
        BuildFishStyled(&fish_[i].spr, fw, fh, st);
        fish_[i].amp_base = 4.0f + (float)(esp_random() % 60) / 10.0f;
        fish_[i].speed = 0.50f + (float)(esp_random() % 90) / 100.0f;
    }

    for (int i = 0; i < kMaxFish; i++) {
        fish_[i].enabled = (i < species_count_);
    }

    ESP_LOGI(TAG, "framebuffers %ux%u PSRAM ok, %d species pool, showing %d",
             (unsigned)w_, (unsigned)h_, kMaxFish, species_count_);
}

void AquariumView::SpawnFishLocked(Fish& f) {
    f.base_y = (float)(20 + (int)(esp_random() % (uint32_t)(h_ - 96)));
    f.home_y = f.base_y;
    f.x = (float)((int)(esp_random() % (uint32_t)w_));
    f.y = f.base_y;
    f.phase = (float)(esp_random() % 628) / 100.0f;
    f.amp = f.amp_base + (float)(esp_random() % 20) / 10.0f;
    float v = f.speed * (0.6f + (float)(esp_random() % 40) / 100.0f);
    f.vx = (esp_random() % 2 == 0) ? v : -v;
    f.flip = f.vx < 0;
    f.scale = 0.90f + (float)(esp_random() % 36) / 100.0f;   // 个体大小有个体差异
    f.last_x = -9999;
    f.last_y = -9999;
    f.last_w = 0;
    f.last_h = 0;
}

void AquariumView::ResetScene() {
    if (fb_ == nullptr || bg_ == nullptr) {
        return;
    }
    memcpy(fb_, bg_, (size_t)w_ * (size_t)h_ * sizeof(uint16_t));

    for (int i = 0; i < kMaxFish; i++) {
        Fish& f = fish_[i];
        if (f.spr.px == nullptr || !f.enabled) {
            f.last_x = -9999;
            f.last_y = -9999;
            continue;
        }
        SpawnFishLocked(f);
    }
    for (auto& b : bubbles_) {
        b.active = false;
        b.last_x = -9999;
        b.last_y = -9999;
    }
    for (auto& fd : food_) {
        fd.active = false;
        fd.last_x = -9999;
        fd.last_y = -9999;
    }
    frame_ = 0;
}

/* ---------------- 绘制 ---------------- */

void AquariumView::RestoreBg(int x0, int y0, int x1, int y1) {
    if (fb_ == nullptr || bg_ == nullptr) {
        return;
    }
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > w_) x1 = w_;
    if (y1 > h_) y1 = h_;
    if (x0 >= x1 || y0 >= y1) {
        return;
    }
    const size_t row_bytes = (size_t)(x1 - x0) * sizeof(uint16_t);
    for (int y = y0; y < y1; y++) {
        memcpy(&fb_[y * w_ + x0], &bg_[y * w_ + x0], row_bytes);
    }
}

void AquariumView::Blit(const Sprite& s, int dx, int dy, bool flip, float scale) {
    if (s.px == nullptr || s.mask == nullptr || fb_ == nullptr || scale <= 0.05f) {
        return;
    }
    const int dw = (int)lroundf((float)s.w * scale);
    const int dh = (int)lroundf((float)s.h * scale);
    if (dw <= 0 || dh <= 0) {
        return;
    }
    for (int sy = 0; sy < dh; sy++) {
        int y = dy + sy;
        if (y < 0 || y >= h_) {
            continue;
        }
        int src_y = sy * s.h / dh;
        const uint16_t* srow = &s.px[src_y * s.w];
        const uint8_t* mrow = &s.mask[src_y * s.w];
        for (int sx = 0; sx < dw; sx++) {
            int x = dx + sx;
            if (x < 0 || x >= w_) {
                continue;
            }
            int src_x = sx * s.w / dw;
            if (flip) {
                src_x = s.w - 1 - src_x;
            }
            if (!mrow[src_x]) {
                continue;
            }
            fb_[y * w_ + x] = srow[src_x];
        }
    }
}

void AquariumView::DrawBubble(int cx, int cy, int r) {
    const uint16_t ring = RGB565(198, 236, 246);
    const uint16_t hi = RGB565(235, 250, 255);
    for (int y = -r; y <= r; y++) {
        for (int x = -r; x <= r; x++) {
            float d = sqrtf((float)(x * x + y * y));
            bool on_ring = (d <= (float)r) && (d > (float)r - 1.15f);
            bool highlight = (x == -r / 2) && (y == -r / 2) && (r >= 3);
            if (on_ring) {
                PutPixel(fb_, w_, h_, cx + x, cy + y, ring);
            } else if (highlight) {
                PutPixel(fb_, w_, h_, cx + x, cy + y, hi);
            }
        }
    }
}

void AquariumView::DrawFood(int cx, int cy) {
    const uint16_t c_hi = RGB565(250, 214, 132);
    const uint16_t c_mid = RGB565(226, 172, 78);
    const uint16_t c_lo = RGB565(158, 108, 42);
    // 直径约 5px 的圆粒，比原来的十字形大一倍多
    for (int y = -2; y <= 2; y++) {
        for (int x = -2; x <= 2; x++) {
            float d = (float)(x * x + y * y);
            if (d > 5.4f) {
                continue;
            }
            uint16_t c = (d <= 0.6f) ? c_hi : ((d <= 2.7f) ? c_mid : c_lo);
            PutPixel(fb_, w_, h_, cx + x, cy + y, c);
        }
    }
}

void AquariumView::StepFrame() {
    if (!visible_ || fb_ == nullptr) {
        return;
    }
    frame_++;

    // 脏区网格：只提交变化过的格子，避免每帧整屏 112KB 刷屏
    const int kCols = 4;
    const int kRows = 4;
    const int cell_w = (w_ + kCols - 1) / kCols;
    const int cell_h = (h_ + kRows - 1) / kRows;
    bool dirty[kRows][kCols];
    memset(dirty, 0, sizeof(dirty));

    auto mark = [&](int x0, int y0, int x1, int y1) {
        if (x1 <= 0 || y1 <= 0 || x0 >= w_ || y0 >= h_) {
            return;
        }
        if (x0 < 0) x0 = 0;
        if (y0 < 0) y0 = 0;
        if (x1 > w_) x1 = w_;
        if (y1 > h_) y1 = h_;
        int c0 = x0 / cell_w, c1 = (x1 - 1) / cell_w;
        int r0 = y0 / cell_h, r1 = (y1 - 1) / cell_h;
        for (int r = r0; r <= r1 && r < kRows; r++) {
            for (int c = c0; c <= c1 && c < kCols; c++) {
                dirty[r][c] = true;
            }
        }
    };

    // 1) 用静态背景擦掉上一帧的鱼和气泡
    for (auto& f : fish_) {
        if (f.enabled && f.spr.px != nullptr && f.last_x > -9000) {
            RestoreBg(f.last_x, f.last_y, f.last_x + f.last_w, f.last_y + f.last_h);
            mark(f.last_x, f.last_y, f.last_x + f.last_w, f.last_y + f.last_h);
        }
    }
    for (auto& b : bubbles_) {
        if (b.active && b.last_x > -9000) {
            RestoreBg(b.last_x - b.r - 1, b.last_y - b.r - 1, b.last_x + b.r + 2, b.last_y + b.r + 2);
            mark(b.last_x - b.r - 1, b.last_y - b.r - 1, b.last_x + b.r + 2, b.last_y + b.r + 2);
        }
    }
    for (auto& fd : food_) {
        if (fd.active && fd.last_x > -9000) {
            RestoreBg(fd.last_x - 5, fd.last_y - 5, fd.last_x + 6, fd.last_y + 6);
            mark(fd.last_x - 5, fd.last_y - 5, fd.last_x + 6, fd.last_y + 6);
        }
    }

    // 2) 更新并绘制鱼（有鱼食就追过去）
    for (auto& f : fish_) {
        if (f.spr.px == nullptr || !f.enabled) {
            continue;
        }
        float sw = (float)f.spr.w * f.scale;
        float sh = (float)f.spr.h * f.scale;
        const float cx_fish = f.x + sw * 0.5f;

        // 找最近的一粒鱼食
        Food* target = nullptr;
        float best = 1e9f;
        for (auto& fd : food_) {
            if (!fd.active) {
                continue;
            }
            float d = fabsf(fd.x - cx_fish) + fabsf(fd.y - f.y) * 0.6f;
            if (d < best) {
                best = d;
                target = &fd;
            }
        }

        if (target != nullptr) {
            // 朝食物转向，速度逐步逼近
            float want = (target->x > cx_fish) ? 1.7f * f.speed : -1.7f * f.speed;
            f.vx += (want - f.vx) * 0.10f;
            if (fabsf(f.vx) < 0.25f) {
                f.vx = (want > 0) ? 0.25f : -0.25f;
            }
            // 高度慢慢贴向食物
            f.base_y += (target->y - f.base_y) * 0.10f;
        } else {
            // 没有食物：速度回落到巡游速度，高度回巡航线
            float cruise = (f.vx > 0) ? 0.9f * f.speed : -0.9f * f.speed;
            f.vx += (cruise - f.vx) * 0.05f;
            f.base_y += (f.home_y - f.base_y) * 0.05f;
        }
        if (f.base_y < 12) f.base_y = 12;
        if (f.base_y > (float)(h_ - 34) - sh) f.base_y = (float)(h_ - 34) - sh;

        f.phase += 0.16f;
        f.x += f.vx;
        f.y = f.base_y + sinf(f.phase) * f.amp;

        if (f.vx > 0 && f.x > (float)w_) {
            f.x = -sw - 1.0f;
            f.home_y = (float)(18 + (int)(esp_random() % (uint32_t)(h_ - 92)));
            f.base_y = f.home_y;
        } else if (f.vx < 0 && f.x < -sw) {
            f.x = (float)w_ + 1.0f;
            f.home_y = (float)(18 + (int)(esp_random() % (uint32_t)(h_ - 92)));
            f.base_y = f.home_y;
        }
        f.flip = f.vx < 0;

        int dw = (int)lroundf(sw);
        int dh = (int)lroundf(sh);
        if (dw < 1) dw = 1;
        if (dh < 1) dh = 1;
        int dx = (int)lroundf(f.x);
        int dy = (int)lroundf(f.y);

        // 吃到鱼食：鱼嘴位置（朝向侧的头部）碰到食物
        float mouth_x = (float)dx + (f.flip ? (float)dw * 0.30f : (float)dw * 0.75f);
        float mouth_y = (float)dy + (float)dh * 0.5f;
        for (auto& fd : food_) {
            if (!fd.active) {
                continue;
            }
            float ddx = fd.x - mouth_x;
            float ddy = fd.y - mouth_y;
            if (ddx * ddx + ddy * ddy < 42.0f) {   // 约 6.5px
                fd.active = false;
                fd.last_x = -9999;
                eaten_++;
                UpdateTitleLocked();
                f.phase += 0.9f;                    // 吃到了，摆一下尾
                // 吃鱼食会长大，最多长到 2.2 倍
                if (f.scale < 2.2f) {
                    f.scale += 0.06f;
                    if (f.scale > 2.2f) {
                        f.scale = 2.2f;
                    }
                }
            }
        }

        Blit(f.spr, dx, dy, f.flip, f.scale);
        mark(dx, dy, dx + dw, dy + dh);
        f.last_x = dx;
        f.last_y = dy;
        f.last_w = dw;
        f.last_h = dh;
    }

    // 3) 鱼食下落
    for (auto& fd : food_) {
        if (!fd.active) {
            continue;
        }
        fd.phase += 0.25f;
        fd.y += fd.vy;
        float fx = fd.x + sinf(fd.phase) * 1.2f;
        if (fd.y > (float)(h_ - 26)) {              // 落到沙面就停住，慢慢沉进沙里
            fd.vy *= 0.6f;
            fd.y = (float)(h_ - 26);
        }
        if (fd.vy < 0.05f) {
            fd.active = false;
            fd.last_x = -9999;
            continue;
        }
        int cx = (int)lroundf(fx);
        int cy = (int)lroundf(fd.y);
        DrawFood(cx, cy);
        mark(cx - 3, cy - 3, cx + 4, cy + 4);
        fd.last_x = cx;
        fd.last_y = cy;
    }

    // 4) 气泡
    for (int i = 0; i < 14; i++) {
        Bubble& b = bubbles_[i];
        if (!b.active) {
            if ((esp_random() % 100) < 3) {
                b.active = true;
                b.x = (float)(8 + (int)(esp_random() % (uint32_t)(w_ - 16)));
                b.y = (float)(h_ - 24 - (int)(esp_random() % 20));
                b.vy = 0.5f + (float)(esp_random() % 60) / 100.0f;
                b.r = 1 + (int)(esp_random() % 3);
                b.wobble = (float)(esp_random() % 628) / 100.0f;
            } else {
                continue;
            }
        }
        b.wobble += 0.12f;
        b.y -= b.vy;
        float bx = b.x + sinf(b.wobble) * 2.0f;
        if (b.y < 4) {
            b.active = false;
            b.last_x = -9999;
            continue;
        }
        int cx = (int)lroundf(bx);
        int cy = (int)lroundf(b.y);
        DrawBubble(cx, cy, b.r);
        mark(cx - b.r - 1, cy - b.r - 1, cx + b.r + 2, cy + b.r + 2);
        b.last_x = cx;
        b.last_y = cy;
    }

    // 5) 只提交脏区格子
    for (int r = 0; r < kRows; r++) {
        for (int c = 0; c < kCols; c++) {
            if (!dirty[r][c]) {
                continue;
            }
            lv_area_t area;
            area.x1 = c * cell_w;
            area.y1 = r * cell_h;
            area.x2 = area.x1 + cell_w - 1;
            area.y2 = area.y1 + cell_h - 1;
            if (area.x2 > w_ - 1) area.x2 = w_ - 1;
            if (area.y2 > h_ - 1) area.y2 = h_ - 1;
            lv_obj_invalidate_area(canvas_, &area);
        }
    }

    // 帧率统计：每 60 帧打一条，方便判断卡不卡
    static uint32_t s_frames = 0;
    static int64_t s_t0 = 0;
    if (s_t0 == 0) {
        s_t0 = esp_timer_get_time();
    }
    s_frames++;
    if (s_frames % 60 == 0) {
        int64_t now = esp_timer_get_time();
        int64_t dt = now - s_t0;
        if (dt > 0) {
            ESP_LOGI(TAG, "fps=%.1f  %.1f ms/frame  heap=%uKB psram=%uKB",
                     (float)(60 * 1000000.0 / (double)dt),
                     (float)dt / 60000.0f,
                     (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024),
                     (unsigned)(heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 1024));
        }
        s_t0 = now;
    }
}

void AquariumView::TimerCallback(lv_timer_t* timer) {
    auto* self = static_cast<AquariumView*>(lv_timer_get_user_data(timer));
    if (self != nullptr) {
        self->StepFrame();
    }
}

/* ---------------- 生命周期 ---------------- */

void AquariumView::EnsureCreated() {
    if (created_ || !inited_) {
        return;
    }
    created_ = true;

    BuildResources();
    if (fb_ == nullptr || bg_ == nullptr) {
        ESP_LOGE(TAG, "no framebuffer, aquarium disabled");
        inited_ = false;
        created_ = false;
        return;
    }

    root_ = lv_obj_create(lv_layer_top());
    lv_obj_set_size(root_, w_, h_);
    lv_obj_set_pos(root_, 0, 0);
    lv_obj_set_style_radius(root_, 0, 0);
    lv_obj_set_style_border_width(root_, 0, 0);
    lv_obj_set_style_pad_all(root_, 0, 0);
    lv_obj_set_style_bg_color(root_, lv_color_hex(0x061428), 0);
    lv_obj_set_style_bg_opa(root_, LV_OPA_COVER, 0);
    lv_obj_remove_flag(root_, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(root_, LV_OBJ_FLAG_HIDDEN);

    canvas_ = lv_canvas_create(root_);
    lv_canvas_set_buffer(canvas_, fb_, w_, h_, LV_COLOR_FORMAT_RGB565);
    lv_obj_set_pos(canvas_, 0, 0);
    lv_obj_remove_flag(canvas_, LV_OBJ_FLAG_SCROLLABLE);

    UpdateTitleLocked();   // title_ 为空时不做任何事，顶部不再显示英文

    ResetScene();

    timer_ = lv_timer_create(&AquariumView::TimerCallback, 45, this);
    if (timer_ != nullptr) {
        lv_timer_pause(timer_);
    }
    ESP_LOGI(TAG, "aquarium layer created");
}

void AquariumView::ApplyVisibleLocked(bool visible) {
    if (visible) {
        if (!visible_) {
            visible_ = true;
            ResetScene();
            lv_obj_remove_flag(root_, LV_OBJ_FLAG_HIDDEN);
            lv_obj_move_foreground(root_);
            // 鱼缸全屏不透明，把下面的主界面隐掉，省掉每帧无用重绘
            lv_obj_add_flag(lv_screen_active(), LV_OBJ_FLAG_HIDDEN);
            if (timer_ != nullptr) {
                lv_timer_resume(timer_);
            }
            lv_obj_invalidate(root_);
            ESP_LOGI(TAG, "aquarium ON");
        }
    } else {
        if (visible_) {
            visible_ = false;
            lv_obj_add_flag(root_, LV_OBJ_FLAG_HIDDEN);
            lv_obj_remove_flag(lv_screen_active(), LV_OBJ_FLAG_HIDDEN);
            if (timer_ != nullptr) {
                lv_timer_pause(timer_);
            }
            lv_obj_invalidate(lv_screen_active());
            ESP_LOGI(TAG, "aquarium OFF");
        }
    }
}

bool AquariumView::SetVisible(bool visible) {
    if (!inited_) {
        ESP_LOGW(TAG, "SetVisible before Init");
        return false;
    }
    if (!lvgl_port_lock(2000)) {
        ESP_LOGE(TAG, "lvgl lock timeout");
        return false;
    }

    EnsureCreated();
    if (root_ == nullptr) {
        lvgl_port_unlock();
        return false;
    }
    ApplyVisibleLocked(visible);

    lvgl_port_unlock();
    return true;
}

void AquariumView::UpdateTitleLocked() {
    if (title_ == nullptr) {
        return;
    }
    lv_label_set_text_fmt(title_, "%d SP   FED %d", species_count_, eaten_);
}

void AquariumView::DropFoodLocked(int count) {
    for (int i = 0; i < 12 && count > 0; i++) {
        Food& fd = food_[i];
        if (fd.active) {
            continue;
        }
        fd.active = true;
        fd.x = (float)(16 + (int)(esp_random() % (uint32_t)(w_ - 32)));
        fd.y = (float)(-2 - (int)(esp_random() % 24));
        fd.vy = 0.32f + (float)(esp_random() % 30) / 100.0f;
        fd.phase = (float)(esp_random() % 628) / 100.0f;
        fd.last_x = -9999;
        fd.last_y = -9999;
        count--;
    }
    frame_ = frame_;  // 下一帧自然重绘
    ESP_LOGI(TAG, "food dropped, eaten=%d", eaten_);
}

bool AquariumView::Feed(int count) {
    if (count < 1) {
        count = 1;
    }
    if (count > 12) {
        count = 12;
    }
    if (!inited_) {
        ESP_LOGW(TAG, "Feed before Init");
        return false;
    }
    if (!lvgl_port_lock(2000)) {
        ESP_LOGE(TAG, "lvgl lock timeout");
        return false;
    }

    EnsureCreated();
    if (root_ == nullptr) {
        lvgl_port_unlock();
        return false;
    }
    ApplyVisibleLocked(true);   // 喂鱼顺手把鱼缸弹出来
    DropFoodLocked(count);
    lv_obj_invalidate(canvas_);

    lvgl_port_unlock();
    return true;
}

bool AquariumView::Toggle() {
    return SetVisible(!visible_);
}

void AquariumView::LoadSettings() {
    Settings settings("aqua", false);
    int n = settings.GetInt("species", species_count_);
    if (n < 1) n = 1;
    if (n > kMaxFish) n = kMaxFish;
    species_count_ = n;
}

void AquariumView::SaveSettings(int count) {
    Settings settings("aqua", true);
    settings.SetInt("species", count);
}

void AquariumView::ApplySpeciesLocked() {
    // 只动变化的那几条鱼：新增的当场投放到水里，减少的把它的最后一帧擦掉，
    // 其它鱼继续按原轨迹游，画面不整屏重排
    for (int i = 0; i < kMaxFish; i++) {
        Fish& f = fish_[i];
        if (f.spr.px == nullptr) {
            continue;
        }
        bool want = (i < species_count_);
        if (want && !f.enabled) {
            SpawnFishLocked(f);
            f.enabled = true;
        } else if (!want && f.enabled) {
            if (f.last_x > -9000 && f.last_w > 0 && f.last_h > 0) {
                RestoreBg(f.last_x, f.last_y, f.last_x + f.last_w, f.last_y + f.last_h);
            }
            f.last_x = -9999;
            f.last_y = -9999;
            f.enabled = false;
        }
    }
    UpdateTitleLocked();
    if (visible_ && canvas_ != nullptr) {
        lv_obj_invalidate(canvas_);
    }
}

bool AquariumView::SetSpeciesCount(int count) {
    if (count < 1) {
        count = 1;
    }
    if (count > kMaxFish) {
        count = kMaxFish;
    }
    if (!inited_) {
        ESP_LOGW(TAG, "SetSpeciesCount before Init");
        return false;
    }
    if (!lvgl_port_lock(2000)) {
        ESP_LOGE(TAG, "lvgl lock timeout");
        return false;
    }
    EnsureCreated();
    if (root_ == nullptr) {
        lvgl_port_unlock();
        return false;
    }
    species_count_ = count;
    ApplySpeciesLocked();
    SaveSettings(count);
    lvgl_port_unlock();

    // 语音调品种时，鱼缸没开就顺手弹出来给用户看
    if (!visible_) {
        SetVisible(true);
    }
    ESP_LOGI(TAG, "species count -> %d", count);
    return true;
}