// WarmSwitch Tint - a fully custom, full-screen Ultrahand overlay (Switch 2, libultrahand).
//
// CONFIG MODE: Starry Night shown across the screen with the live warm tint applied, plus a
//   custom full-width warmth slider and hint text. D-pad left/right adjusts warmth; A applies.
//
// PURE MODE: just the translucent warm layer over the running game, no widgets, no painting.
//   Every input is forwarded to the game. The Ultrahand combo returns to CONFIG MODE;
//   B in config mode returns to the Ultrahand main menu.
//
// No Ultrahand widgets are used anywhere: every pixel is drawn by us into the whole-screen
// framebuffer, so nothing is stuck in Ultrahand's left-hand widget column.
#define TESLA_INIT_IMPL
#include <tesla.hpp>
#include <ounce_backend.h>
#include <cstdio>
#include <cstring>
#include <sys/stat.h>
#include "tint_config.h"
#include "tint_common.h"
#include "tint_warmth.h"
#include "tint_math.h"
#include "overlay_mode.h"

// Embedded Starry Night (raw RGB888, 640x507), linked via starry_data.o (.incbin).
extern const u8 _binary_starry_640x507_rgb_start[];
#define STARRY_W 640
#define STARRY_H 507

// ---- Ultrahand open combo ------------------------------------------------------------
#include "uh_combo.h"
#define UH_CONFIG_PATH "sdmc:/config/ultrahand/config.ini"
static u64 g_uh_combo = 0;

static u64 read_uh_combo() {
    FILE* f = fopen(UH_CONFIG_PATH, "r");
    if (!f) return 0;
    char line[256], combo_text[128] = {0};
    while (fgets(line, sizeof line, f)) {
        char* eq = strstr(line, "key_combo=");
        if (!eq) eq = strstr(line, "mode_combos=");
        if (eq) {
            eq = strchr(eq, '=') + 1;
            size_t n = strcspn(eq, "\r\n");
            if (n >= sizeof combo_text) n = sizeof combo_text - 1;
            memcpy(combo_text, eq, n); combo_text[n] = 0; break;
        }
    }
    fclose(f);
    return uh_combo_from_text(combo_text);
}

static u64 read_all_buttons() {
    u64 mask = 0;
    static const HidNpadIdType ids[] = {
        HidNpadIdType_No1, HidNpadIdType_No2, HidNpadIdType_No3, HidNpadIdType_No4,
        HidNpadIdType_No5, HidNpadIdType_No6, HidNpadIdType_No7, HidNpadIdType_No8,
        HidNpadIdType_Handheld
    };
    for (size_t i = 0; i < sizeof(ids) / sizeof(ids[0]); i++) {
        HidNpadSystemExtState st;
        if (hidGetNpadStatesSystemExt(ids[i], &st, 1) == 1 &&
            (st.attributes & HidNpadAttribute_IsConnected) != 0)
            mask |= st.buttons;
    }
    return mask;
}
static bool uh_combo_held() { return g_uh_combo && (read_all_buttons() & g_uh_combo) == g_uh_combo; }
static void return_to_ultrahand() { tsl::setNextOverlay(returnOverlayPath); tsl::Overlay::get()->close(); }

// ---- Warm-tint state ------------------------------------------------------------------
static int        g_warmth  = 8;
static bool       g_tint_on = false;
static bool       g_advanced = false;
static TintConfig g_cfg;

static void save_warmth(int index) {
    g_warmth = index;
    tint_config_load(&g_cfg);
    warmth_apply(&g_cfg, index);
    g_cfg.enabled = 1;
    g_cfg.ui_owner = 0;
    g_cfg.heartbeat_ms = tint_wall_ms();
    tint_config_save(&g_cfg);
}

// Advanced edit: write a_pct/f directly (custom values, not a preset), keep other fields.
static void save_advanced() {
    g_cfg.enabled = 1;
    g_cfg.ui_owner = 0;
    g_cfg.heartbeat_ms = tint_wall_ms();
    tint_config_save(&g_cfg);
}

static inline void starry_px(int sx, int sy, u8& r, u8& g, u8& b) {
    if (sx < 0) sx = 0;
    if (sx >= STARRY_W) sx = STARRY_W - 1;
    if (sy < 0) sy = 0;
    if (sy >= STARRY_H) sy = STARRY_H - 1;
    const u8* p = _binary_starry_640x507_rgb_start + ((size_t)sy * STARRY_W + sx) * 3;
    r = p[0]; g = p[1]; b = p[2];
}

// ---- CONFIG MODE ---------------------------------------------------------------------
class ConfigLayer : public tsl::elm::Element {
public:
    virtual void draw(tsl::gfx::Renderer* r) override {
        tsl::gfx::Renderer::ScreenFrameScope scope(*r);
        const int W = tsl::cfg::FramebufferWidth;
        const int H = tsl::cfg::FramebufferHeight;

        static u32* line = nullptr;
        if (!line) line = new u32[W];
        const u8 a8 = (u8)(warmth_alpha_pct(g_warmth) * 255 / 100);
        const u8 f8 = (u8)warmth_floor(g_warmth);
        for (int y = 0; y < H; ++y) {
            const int sy = y * STARRY_H / H;
            for (int x = 0; x < W; ++x) {
                u8 R, G, B;
                starry_px(x * STARRY_W / W, sy, R, G, B);
                u8 tr, tg, tb;
                tint_apply_rgb(R, G, B, f8, a8, &tr, &tg, &tb);
                line[x] = (u32)tr | ((u32)tg << 8) | ((u32)tb << 16) | 0xFF000000u;
            }
            r->drawBitmap(0, y, W, 1, (const u8*)line);
        }

        r->drawString("WarmSwitch", false, 40, 56, 34, tsl::Color(0xF, 0xE, 0x8, 0xF));

        if (!g_advanced) {
            const int sx = 60, sw = W - 120, sy = H - 150;
            for (int i = 0; i < sw; i += 4) {
                const int idx = i * (WARMTH_COUNT - 1) / sw;
                const int a = warmth_alpha_pct(idx);
                r->drawRect(sx + i, sy, 4, 16, tsl::Color(0xF, 0x7, 0x2, (u8)(a * 15 / 100)));
            }
            r->drawRect(sx, sy, sw, 2, tsl::Color(0x8, 0x8, 0x8, 0xF));
            const int hx = sx + (g_warmth * sw / (WARMTH_COUNT - 1));
            r->drawRect(hx - 4, sy - 8, 8, 32, tsl::Color(0xF, 0xF, 0xF, 0xF));
            char klabel[48];
            std::snprintf(klabel, sizeof klabel, "%d K", warmth_kelvin(g_warmth));
            r->drawString(klabel, false, sx, sy - 44, 26, tsl::Color(0xF, 0xF, 0xF, 0xF));
            r->drawString("COOL", false, sx, sy + 26, 18, tsl::Color(0x9, 0xB, 0xF, 0xF));
            r->drawString("WARM", false, sx + sw - 60, sy + 26, 18, tsl::Color(0xF, 0x9, 0x6, 0xF));
        } else {
            // Advanced: Alpha (dim) and Red Floor sliders, matching warmswitch-ctl.
            // Kept above the shared A/B/X hint lines (H-90 / H-60) so nothing overlaps.
            r->drawString("ADVANCED SETTINGS", false, 40, 110, 22, tsl::Color(0xF, 0xD, 0x8, 0xF));
            char vbuf[24];
            // Alpha slider
            r->drawString("ALPHA (DIM)", false, 60, H - 280, 20, tsl::Color(0xD, 0xD, 0xD, 0xF));
            r->drawRect(280, H - 280, 500, 14, tsl::Color(0x3, 0x3, 0x4, 0xF));
            r->drawRect(280, H - 280, g_cfg.a_pct * 500 / TINT_A_MAX, 14, tsl::Color(0xF, 0x7, 0x2, 0xF));
            std::snprintf(vbuf, sizeof vbuf, "%d%%", g_cfg.a_pct);
            r->drawString(vbuf, false, 800, H - 280, 20, tsl::Color(0xF, 0xF, 0xF, 0xF));
            // Red Floor slider
            r->drawString("RED FLOOR", false, 60, H - 220, 20, tsl::Color(0xD, 0xD, 0xD, 0xF));
            r->drawRect(280, H - 220, 500, 14, tsl::Color(0x3, 0x3, 0x4, 0xF));
            r->drawRect(280, H - 220, g_cfg.f * 500 / TINT_F_MAX, 14, tsl::Color(0xF, 0x4, 0x2, 0xF));
            std::snprintf(vbuf, sizeof vbuf, "%d", g_cfg.f);
            r->drawString(vbuf, false, 800, H - 220, 20, tsl::Color(0xF, 0xF, 0xF, 0xF));
            r->drawString("Up/Down: alpha    Left/Right: red floor", false, 60, H - 160, 18, tsl::Color(0xA, 0xA, 0xA, 0xF));
        }

        r->drawString("< / > : adjust warmth      A : apply & tint game      B : Ultrahand menu", false,
                      60, H - 90, 20, tsl::Color(0xD, 0xD, 0xD, 0xF));
        r->drawString("X : advanced settings      In tint mode, press your Ultrahand combo to return to these settings.", false,
                      60, H - 60, 18, tsl::Color(0xA, 0xA, 0xA, 0xF));
    }
    virtual void layout(u16, u16, u16, u16) override {}
    virtual bool handleInput(u64, u64, const HidTouchState&, HidAnalogStickState, HidAnalogStickState) override {
        return false;
    }
};

// ---- PURE MODE: only the warm layer, input forwarded to the game ----------------------
class PureLayer : public tsl::elm::Element {
public:
    virtual void draw(tsl::gfx::Renderer* r) override {
        tsl::gfx::Renderer::ScreenFrameScope scope(*r);
        const int W = tsl::cfg::FramebufferWidth;
        const int H = tsl::cfg::FramebufferHeight;
        const int a = warmth_alpha_pct(g_warmth);
        r->drawRect(0, 0, W, H, tsl::Color(0xF, 0x7, 0x2, (u8)(a * 15 / 100)));
    }
    virtual void layout(u16, u16, u16, u16) override {}
    virtual bool handleInput(u64, u64, const HidTouchState&, HidAnalogStickState, HidAnalogStickState) override {
        return false;
    }
};

class ConfigGui;

class PureGui : public tsl::Gui {
public:
    virtual tsl::elm::Element* createUI() override { return new PureLayer(); }
    virtual void update() override {
        tsl::hlp::requestForeground(false);
        tsl::gfx::Renderer::s_opacity = 1.0f;   // no fade animation
        if (tint_overlay_action(1, uh_combo_held(), 0, 0) == TintAction_EnterConfig) {
            tsl::defaultBackgroundColor = tsl::Color(0x2, 0x2, 0x3, 0xF);
            tsl::changeTo<ConfigGui>();
        }
    }
    virtual bool handleInput(u64 keysDown, u64, const HidTouchState&, HidAnalogStickState, HidAnalogStickState) override {
        return (keysDown & HidNpadButton_B) != 0;
    }
};

class ConfigGui : public tsl::Gui {
public:
    virtual tsl::elm::Element* createUI() override { return new ConfigLayer(); }
    virtual void update() override {
        tsl::gfx::Renderer::s_opacity = 1.0f;   // no fade animation
        // Config mode must own input (block the game), unlike pure mode which forwards it.
        tsl::hlp::requestForeground(true);
        const u64 held = read_all_buttons();
        const u64 now = armTicksToNs(armGetSystemTick()) / 1000000ULL;
        if (now - m_lastChange > 120) {
            if (!g_advanced) {
                if (held & HidNpadButton_Left)  { if (g_warmth > 0) { save_warmth(g_warmth - 1); m_lastChange = now; } }
                if (held & HidNpadButton_Right) { if (g_warmth < WARMTH_COUNT - 1) { save_warmth(g_warmth + 1); m_lastChange = now; } }
            } else {
                bool changed = false;
                if (held & HidNpadButton_Up)    { if (g_cfg.a_pct < TINT_A_MAX) { g_cfg.a_pct++; changed = true; } }
                if (held & HidNpadButton_Down)  { if (g_cfg.a_pct > 0)          { g_cfg.a_pct--; changed = true; } }
                if (held & HidNpadButton_Left)  { if (g_cfg.f > 0)              { g_cfg.f--; changed = true; } }
                if (held & HidNpadButton_Right) { if (g_cfg.f < TINT_F_MAX)     { g_cfg.f++; changed = true; } }
                if (changed) { g_warmth = warmth_from_values(g_cfg.a_pct, g_cfg.f); save_advanced(); m_lastChange = now; }
            }
        }
    }
    // A/B are handled here, on Ultrahand's per-frame keysDown edge, so even a quick tap is caught
    // (polling held state in update() could miss a tap that starts and ends within one frame).
    virtual bool handleInput(u64 keysDown, u64, const HidTouchState&, HidAnalogStickState, HidAnalogStickState) override {
        if (tint_config_action((keysDown & HidNpadButton_X) != 0) == TintConfigAction_ToggleAdvanced) {
            g_advanced = !g_advanced;
            return true;
        }
        const TintOverlayAction action = tint_overlay_action(0, 0,
            (keysDown & HidNpadButton_A) != 0, (keysDown & HidNpadButton_B) != 0);
        if (action == TintAction_EnterPure) {
            g_tint_on = true;
            tsl::defaultBackgroundColor = tsl::Color(0, 0, 0, 0);
            tsl::changeTo<PureGui>();
        } else if (action == TintAction_ExitToUltrahand) {
            return_to_ultrahand();
        }
        return true;
    }
private:
    u64 m_lastChange = 0;
};

class TintOverlay : public tsl::Overlay {
public:
    virtual void initServices() override {
        tsl::hlp::doWithSmSession([] {
            fsInitialize();
            fsdevMountSdmc();
            mkdir("sdmc:/switch", 0777);
            mkdir("sdmc:/switch/warmswitch-daemon", 0777);
        });
        tint_config_load(&g_cfg);
        g_warmth = warmth_from_values(g_cfg.a_pct, g_cfg.f);
        g_uh_combo = read_uh_combo();

        // Ultrahand normally hides the current overlay on its open combo. Disable that hide
        // path so only our PureGui handles it (pure -> config); opening still works.
        tsl::disableHiding = true;

        tsl::defaultBackgroundColor = tsl::Color(0x2, 0x2, 0x3, 0xF);
        uhBackendOverlayStays();
    }
    virtual void exitServices() override { fsdevUnmountAll(); fsExit(); }
    virtual std::unique_ptr<tsl::Gui> loadInitialGui() override {
        return std::make_unique<ConfigGui>();
    }
};

int main(int argc, char* argv[]) {
    tsl::gfx::Renderer::s_wantScreenFrame = true;
    return tsl::loop<TintOverlay>(argc, argv);
}
