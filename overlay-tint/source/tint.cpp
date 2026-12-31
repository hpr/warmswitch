// WarmSwitch persistent-tint overlay for Switch 2 (libultrahand).
//
// Unlike the settings-page overlay, this .ovl STAYS SHOWN so its process keeps the applet
// resource user id that Switch 2's C (GameChat) button requires. Holding C toggles the tint.
//
//   enabled  -> the whole framebuffer is a translucent warm layer (game shows behind, tinted)
//   disabled -> the framebuffer is 100% transparent (game shows through untouched)
//
// The overlay never takes input from the game: hlp::requestForeground(false) hands input back,
// so the game stays fully playable while the warm layer is composited over it (premultiplied
// alpha, exactly like UltraGB's always-shown player).
#define TESLA_INIT_IMPL
#include <tesla.hpp>
#include <ounce_backend.h>
#include <cstdio>
#include <cstring>
#include <sys/stat.h>
#include "tint_config.h"
#include "tint_common.h"
#include "tint_warmth.h"

// ---- C (GameChat) button: read its LIFO from HID shared memory ------------------------
// This works here (and not in the bare plugin) because an .ovl NRO has a real aruid.
#define CHAT_LIFO_OFFSET   0x3E000
#define CHAT_SLOT_COUNT    17
#define CHAT_HEADER_BYTES  0x20
#define CHAT_ENTRY_BYTES   0x18
#define CHAT_BUTTONS_OFF   0x10

static int chat_slots_down() {
    const u8* mem = (const u8*)hidGetSharedmemAddr();
    if (!mem) return -1;
    u32 hdr = 0;
    memcpy(&hdr, mem + CHAT_LIFO_OFFSET, 4);
    if (hdr != CHAT_SLOT_COUNT) return -1;
    int n = 0;
    for (int i = 0; i < CHAT_SLOT_COUNT; ++i) {
        u32 b = 0;
        memcpy(&b, mem + CHAT_LIFO_OFFSET + CHAT_HEADER_BYTES + (size_t)i * CHAT_ENTRY_BYTES + CHAT_BUTTONS_OFF, 4);
        if (b & 1u) ++n;
    }
    return n;
}

static void chat_setup() {
    if (R_FAILED(hidsysInitialize())) return;
    const u64 aruid = appletGetAppletResourceUserId();
    serviceDispatchIn(hidsysGetServiceSession(), 181, aruid, .in_send_pid = true);
    const struct { u8 permit; u8 pad[7]; u64 aruid; } in = { 1, {0,0,0,0,0,0,0}, aruid };
    serviceDispatchIn(hidsysGetServiceSession(), 503, in);
}

static bool chat_hold_edge(u32 hold_ms) {
    static bool down = false, fired = false;
    static u64 down_ms = 0;
    static int s_dbg = 0;
    const int n = chat_slots_down();
    // one-time + on-change diagnostic so we can see why C isn't registering
    if (s_dbg < 40) {
        const u8* mem = (const u8*)hidGetSharedmemAddr();
        u32 hdr = 0;
        if (mem) memcpy(&hdr, mem + CHAT_LIFO_OFFSET, 4);
        FILE* lf = fopen("sdmc:/switch/warmswitch-daemon/tint-chat.log", "a");
        if (lf) { fprintf(lf, "[chat] mem=%p hdr=%u n=%d\n", mem, (unsigned)hdr, n); fclose(lf); }
        ++s_dbg;
    }
    if (n < 0) return false;
    const u64 now = armTicksToNs(armGetSystemTick()) / 1000000ULL;
    if (n == 0) { down = false; fired = false; return false; }
    if (!down) { down = true; down_ms = now; fired = false; }
    if (n == CHAT_SLOT_COUNT && !fired && (now - down_ms) >= hold_ms) { fired = true; return true; }
    return false;
}

// ---- Warm-tint state ------------------------------------------------------------------
static bool       g_tint_on = false;
static int        g_warmth  = 8;
static TintConfig g_cfg;

// ---- Ultrahand open combo (read /config/ultrahand/config.ini key_combo) ----------------
#include "uh_combo.h"
#define UH_CONFIG_PATH "sdmc:/config/ultrahand/config.ini"
static u64 g_uh_combo = 0;

static u64 read_uh_combo() {
    FILE* f = fopen(UH_CONFIG_PATH, "r");
    if (!f) return 0;
    char line[256];
    char combo_text[128] = {0};
    while (fgets(line, sizeof line, f)) {
        char* eq = strstr(line, "key_combo=");
        if (!eq) eq = strstr(line, "mode_combos=");
        if (eq) {
            eq = strchr(eq, '=') + 1;
            size_t n = strcspn(eq, "\r\n");
            if (n >= sizeof combo_text) n = sizeof combo_text - 1;
            memcpy(combo_text, eq, n);
            combo_text[n] = 0;
            break;
        }
    }
    fclose(f);
    return uh_combo_from_text(combo_text);
}

// Read all npad buttons (standard + system-ext styles) as one HidNpadButton mask.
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

static void tint_apply() {
    warmth_apply(&g_cfg, g_warmth);
    g_cfg.enabled = g_tint_on ? 1 : 0;
}

static tsl::Color tint_color() {
    const int a = warmth_alpha_pct(g_warmth);       // 0..100
    const u8 alpha4 = (u8)((a * 15) / 100);          // 0..15
    return tsl::Color(0xF, 0x7, 0x2, alpha4);        // warm orange, preset-driven alpha
}

// A concrete Element that fills the whole screen with the warm tint (or nothing).
class TintLayer : public tsl::elm::Element {
public:
    virtual void draw(tsl::gfx::Renderer* r) override {
        // Draw into the whole-screen framebuffer (not the small window), so the tint covers the
        // entire display. ScreenFrameScope redirects the renderer to the 1280x720 screen frame.
        tsl::gfx::Renderer::ScreenFrameScope scope(*r);
        if (g_tint_on) {
            const u16 w = tsl::cfg::FramebufferWidth;   // 1280 in the screen frame
            const u16 h = tsl::cfg::FramebufferHeight;  // 720
            r->drawRect(0, 0, w, h, tint_color());
        }
        // disabled: draw nothing -> fully transparent, live game shows through.
    }
    virtual void layout(u16, u16, u16, u16) override {}
    // Consume no input: the game keeps every button.
    virtual bool handleInput(u64, u64, const HidTouchState&, HidAnalogStickState, HidAnalogStickState) override {
        return false;
    }
};

class TintGui : public tsl::Gui {
public:
    virtual tsl::elm::Element* createUI() override {
        return new TintLayer();
    }
    virtual void update() override {
        // tsl's main loop re-claims foreground every frame (hlp::requestForeground(true)).
        // Re-hand input to the game each frame so it stays playable while the tint is shown.
        tsl::hlp::requestForeground(false);

        // Way back to Ultrahand (B deliberately does NOT close the tint). While the tint is on,
        // holding C or the Ultrahand combo returns to the Ultrahand menu. When the tint is off,
        // holding C turns it back on.
        const bool chat = chat_hold_edge(400);
        const bool combo = g_uh_combo && (read_all_buttons() & g_uh_combo) == g_uh_combo;
        if (g_tint_on) {
            if (chat || combo) {
                tsl::setNextOverlay(returnOverlayPath);
                tsl::Overlay::get()->close();
            }
        } else if (chat) {
            g_tint_on = true;
            tint_apply();
        }
    }
    // B must not pop the overlay (goBack -> closes it and kills the tint). Return true to
    // consume it here; B still reaches the game because input is passed through every frame.
    virtual bool handleInput(u64 keysDown, u64, const HidTouchState&, HidAnalogStickState, HidAnalogStickState) override {
        return (keysDown & HidNpadButton_B) != 0;
    }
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
        g_tint_on = g_cfg.enabled != 0;
        g_uh_combo = read_uh_combo();
        chat_setup();

        // The window background must be transparent, else the tint rect draws over an opaque
        // panel and the screen looks solid. Alpha 0 -> only our tint rect is composited.
        tsl::defaultBackgroundColor = tsl::Color(0, 0, 0, 0);

        // Stay shown through HOME, and hand input straight back to the game so it stays playable.
        uhBackendOverlayStays();
        tsl::hlp::requestForeground(false);
    }
    virtual void exitServices() override {
        hidsysExit();
        fsdevUnmountAll();
        fsExit();
    }
    virtual std::unique_ptr<tsl::Gui> loadInitialGui() override {
        return std::make_unique<TintGui>();
    }
};

int main(int argc, char* argv[]) {
    // Draw into a whole-screen frame (not the small default window), so the tint covers the
    // entire display and everything outside it stays transparent (game shows through).
    tsl::gfx::Renderer::s_wantScreenFrame = true;
    return tsl::loop<TintOverlay>(argc, argv);
}
