// warmswitch-daemon.nso: the persistent half of warmswitch, a kaiHEN plugin
// (install as /kaihen/plugins/warmswitch-daemon/warmswitch-daemon.nso;
// names/paths live in common/pkg.h so a rename is one Makefile variable).
//
// WHY THIS EXISTS: the vi2 overlay's grvisor session (vi2:v sel=7) is a SINGLE
// SHARED INSTANCE system-wide - a second open by ANY process fails with
// rc=0x1872.  This plugin is its only holder.  The config UI (warmswitch-ctl.nro)
// renders on its own screen0 application layer and previews the tint in
// software, never touching the overlay.
//
// WHAT IT DRAWS: every overlay pixel is exactly (F, 0, 0, A), blend=2
// (premultiplied), so the compositor computes  out = (F,0,0) + dst*(1-A).
// screen0 (HOME / the game / warmswitch-ctl's UI) keeps rendering UNDERNEATH; the
// tint is a transparent plane, never a replacement for the screen.
//
// STARTUP / MANUAL CONTROL:
//   - /kaihen/plugins/warmswitch-daemon/flags/manual.flag is honored by HEN itself at
//     boot and reload (never autostarts while that file exists).  warmswitch-ctl.nro
//     NEVER hot-starts this plugin (RunPluginAction Start bypasses
//     manual.flag); the ONLY start path is an explicit L-stick click.
//
// FOCUS TRACKING (why the first demo went solid red-black):
//   screen0 is routed to a PID.  If that PID is pinned once and its process
//   later exits (HOME -> game, sshd exit, ...), screen0 points at a dead
//   owner and the compositor shows black behind the tint.  So screen0 is
//   re-routed to whoever is in front NOW, following the same logic nx2-imgui
//   uses: pmdmntGetApplicationProcessId for the running game, a fixed PID
//   lookup for HOME (0x0400000000000072, fallback 0x0400000000001000), and
//   the pdm:qry play-event log to learn whether the game or HOME has focus.
//
// STAND-DOWN IS A REAL REMOVAL (second cause of the solid-red screen):
//   vi2:m2 stays enabled in the old code after stand_down, so the system's
//   own screen0 was still overridden.  Now every stand-down / disable /
//   shutdown first turns the m2 route OFF (libtesla's setRouteEnabled(false):
//   hands screen0 AND screen1 back to the system), then empties the layer.
//
// FILESYSTEM: the plugin must NOT call fsInitialize()/fsdevMountSdmc() - on
// Switch 2 libounce's fsp-srv handle is an OVERRIDE borrowed from HEN
// (shared, own_handle=false) and fsInitialize() domain-converts it, which
// breaks HEN's own FS access.  Instead we open the SD card through HEN's
// proxy root with FsProxyCommand_OpenSdCardFileSystem (18) and mount THAT
// FsFileSystem as "sdmc:" via fsdevMountDevice().
//
// LIFECYCLE:
//   pluginRuntimeInitializeWithService(&ready, &control) makes HEN list this
//   plugin and send Stop/Restart requests to us; pluginServiceAcceptExit()
//   turns those into an event we honour by tearing the overlay down and
//   returning from main (a clean exit).  pluginRuntimeExit() then releases
//   the bootstrap handles.  Power-cycling always clears the overlay too: it
//   is render-only state that lives in this process.
//
// NEVER opens disp:s.  Never modifies HEN/Kanso files.  Never calls
// HenHomebrewCommand 106 (CancelReload) or 107 (ReloadHen).

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <switch.h>
#include <switch/services/applet.h>
#include <switch/nro.h>
#include <switch2/services/vi2.h>
#include <switch/services/audctl.h>
#include <switch/services/gpio.h>
#include <kaihen/plugin.h>
#include <kaihen.h>

#include "tint_common.h"
#include "tint_config.h"
#include "tint_math.h"
#include "vi2_overlay.h"
#include "sys_gate.h"
#include "pkg.h"
#include "uh_combo.h"

// Plugin process setup (see <kaihen/plugin.h>).
// C (GameChat) requires an applet resource user id, which a background kaiHEN plugin does NOT
// have (AppletType_None -> aruid=0, and AppletType_LibraryApplet's appletInitialize() blocks
// forever waiting to be shown). So the C button cannot be read from this daemon; the hand-off
// to Ultrahand uses the configured button combo instead (read via hidGetNpadStatesSystemExt,
// which needs no applet session).
u32 __nx_applet_type     = AppletType_None;
u32 __nx_fs_num_sessions = 3;
void __appInit(void) {}
void __appExit(void) {}

// ~7.4 MB of overlay framebuffers plus headroom; libounce_core (no mimalloc).
size_t __nx_heap_size = 0xC00000;

#define TICK_NS       100000000LL    // 100 ms loop: input/gate poll + config + timer
#define FOCUS_TICKS   10             // re-check who is in front every 1 s
#define PRESENT_EVERY_TICKS 1        // re-present the tint every tick (display needs frames)
static volatile int g_present_tick = 0;

static Service g_fs_root_srv;        // HEN's proxy root (borrowed, never closed)
static int      g_sd_mounted = 0;

// ------------------------------------------------- Ultrahand hand-off (open combo)
// When the user holds Ultrahand's open combo, this daemon releases the vi2 overlay
// and exits, then asks HEN to start nx-ovlloader so Ultrahand opens in our place.
// We read the combo from Ultrahand's own config so it stays in sync automatically.
#define UH_CONFIG_PATH       "sdmc:/config/ultrahand/config.ini"
#define OVLOADER_PLUGIN_NAME "nx-ovlloader"
static u64 g_uh_combo = 0;
static int g_uh_handoff_done = 0;
static int g_tint_wanted = 0;   // latched by TINT_REQUESTED, cleared on the Ultrahand combo

static u64 read_uh_combo(void) {
    FILE* f = fopen(UH_CONFIG_PATH, "r");
    if (!f) return (u64)HidNpadButton_ZL | HidNpadButton_ZR | HidNpadButton_Down;  // stock default
    char line[256];
    char combo_text[128] = {0};
    while (fgets(line, sizeof(line), f)) {
        // find "key_combo=" (or mode_combos=), take everything to end of line
        char* eq = strstr(line, "key_combo=");
        if (!eq) eq = strstr(line, "mode_combos=");
        if (eq) {
            const char* v = eq + strlen(eq == line + 0 ? "" : "");
            v = strchr(line, '=') + 1;
            // trim
            while (*v == ' ' || *v == '\t') ++v;
            size_t n = 0;
            while (v[n] && v[n] != '\r' && v[n] != '\n' && n + 1 < sizeof(combo_text)) { combo_text[n] = v[n]; ++n; }
            combo_text[n] = 0;
            break;
        }
    }
    fclose(f);
    if (!combo_text[0]) return (u64)HidNpadButton_ZL | HidNpadButton_ZR | HidNpadButton_Down;
    u64 m = uh_combo_from_text(combo_text);
    return m ? m : ((u64)HidNpadButton_ZL | HidNpadButton_ZR | HidNpadButton_Down);
}

// Open a HEN homebrew session from inside this plugin (the nx2-imgui Link_OpenHen pattern).
// kaihenGetRoSession uses the hbloader override, which a plugin does NOT have. A plugin opens
// ldr:ro itself with smGetService, calls kaihenAttachProcess to bind RO to its own process,
// then kaihenOpenHomebrewSession. ro is closed on return; the HEN session is owned by the caller.
static int open_hen(Service* out_hen) {
    Service ro = {0};
    Result rc = smGetService(&ro, "ldr:ro");
    if (R_FAILED(rc)) { tint_logf("[handoff] smGetService(ldr:ro) rc=%#x", rc); return 0; }
    rc = kaihenAttachProcess(&ro);
    if (R_FAILED(rc)) { tint_logf("[handoff] kaihenAttachProcess rc=%#x", rc); serviceClose(&ro); return 0; }
    rc = kaihenOpenHomebrewSession(&ro, out_hen);
    serviceClose(&ro);
    if (R_FAILED(rc)) { tint_logf("[handoff] OpenHomebrewSession rc=%#x", rc); return 0; }
    return 1;
}

// Ask HEN to start nx-ovlloader (used on the hand-off out of the daemon).
static void start_ultrahand(void) {
    Service hen;
    if (!open_hen(&hen)) return;
    HenPluginName name;
    memset(&name, 0, sizeof(name));
    snprintf(name.name, sizeof(name.name), "%s", OVLOADER_PLUGIN_NAME);
    Result rc = henRunPluginAction(&hen, &name, HenPluginAction_Start);
    tint_logf("[handoff] start %s rc=%#x", OVLOADER_PLUGIN_NAME, rc);
    serviceClose(&hen);
}

// ------------------------------------------------- tint on demand (Ultrahand hand-off)
#define WS_TINT_REQUEST_FLAG "sdmc:/switch/warmswitch-daemon/TINT_REQUESTED"

static int tint_requested(void) {
    struct stat st;
    return stat(WS_TINT_REQUEST_FLAG, &st) == 0;
}
static void clear_tint_request(void) { remove(WS_TINT_REQUEST_FLAG); }

// Stop nx-ovlloader (a DIFFERENT process, so ForceStop is safe here -- we are not killing
// ourselves). This frees vi2:v for us to take. Used when the Ultrahand overlay requests the tint.
static void kill_ultrahand_loader(void) {
    Service hen;
    if (!open_hen(&hen)) return;
    HenPluginName name;
    memset(&name, 0, sizeof(name));
    snprintf(name.name, sizeof(name.name), "%s", OVLOADER_PLUGIN_NAME);
    Result rc = henRunPluginAction(&hen, &name, HenPluginAction_ForceStop);
    tint_logf("[handoff] ForceStop %s rc=%#x", OVLOADER_PLUGIN_NAME, rc);
    serviceClose(&hen);
}

// Open the overlay on demand. Returns 1 once vi2:v is held and the layer is ready.
// (Definitions live after the Plugin typedef below.)
typedef struct Plugin Plugin;
static int  ensure_overlay_up(Plugin* p);
static void release_overlay(Plugin* p);

// ------------------------------------------------------------------ SD card
// Mount the SD card through HEN's FS proxy root WITHOUT touching the shared
// fsp-srv override.  Modeled on okaihen openSdCardFileSystem(): cmd 18 on the
// borrowed root, out object is a fresh session we own.
static int sd_mount_via_fs_root(void) {
    if (g_sd_mounted) return 1;
    Handle root = pluginRuntimeBorrowFilesystemRoot();
    if (root == INVALID_HANDLE || root == 0) { tint_logf("[fs] no fs_root from HEN"); return 0; }

    serviceCreate(&g_fs_root_srv, root);
    g_fs_root_srv.own_handle = false;          // borrowed from HEN

    FsFileSystem sd;
    Result rc = serviceDispatch(&g_fs_root_srv, 18 /* FsProxyCommand_OpenSdCardFileSystem */,
                                .out_num_objects = 1, .out_objects = &sd.s);
    if (R_FAILED(rc)) { tint_logf("[fs] OpenSdCardFileSystem rc=%#x", rc); return 0; }

    if (fsdevMountDevice("sdmc", sd) == -1) { tint_logf("[fs] fsdevMountDevice failed"); return 0; }
    g_sd_mounted = 1;
    tint_logf("[fs] sdmc: mounted via HEN fs_root (no fsInitialize, shared fsp-srv untouched)");
    return 1;
}

static void sd_unmount(void) {
    if (!g_sd_mounted) return;
    fsdevUnmountDevice("sdmc");
    g_sd_mounted = 0;
}

// ----------------------------------------------------------- who's in front
#define HOME_PID_A 0x0400000000000072ull
#define HOME_PID_B 0x0400000000001000ull

// PID of the running application (game), or 0.  pmdmnt is opened and closed
// per call: keeping it open can stop games from launching.
static u64 game_pid(void) {
    u64 pid = 0;
    if (R_FAILED(pmdmntInitialize())) return 0;
    if (R_FAILED(pmdmntGetApplicationProcessId(&pid))) pid = 0;
    pmdmntExit();
    return pid;
}

// PID of the HOME menu, or 0.
static u64 home_pid(void) {
    u64 pid = 0;
    if (R_FAILED(pmdmntInitialize())) return 0;
    if (R_FAILED(pmdmntGetProcessId(&pid, HOME_PID_A)) && R_FAILED(pmdmntGetProcessId(&pid, HOME_PID_B)))
        pid = 0;
    pmdmntExit();
    return 0 == pid ? 0 : pid;
}

// Read the physical buttons + touch from HID shared memory to feed sys_gate.
// Modelled 1:1 on nx2-imgui's src/overlay/input.cpp (itself a kaiHEN plugin):
//  - must configure at least HEN's pad styles/ids (libkaihen PLUGINS.md):
//    NpadStandard | NpadSystemExt for players 1..8 + Handheld, otherwise HEN's
//    R-button check at game launch loses controllers.
//  - hidsysActivateSleepButton activates the sleep-button sharedmem region
//    that hidGetSleepButtonStates() reads (no applet session required).
static int daemon_hid_ok = 0;
static int daemon_hidsys_ok = 0;

static int daemon_hid_init(void) {
    Result rc = hidInitialize();
    if (R_FAILED(rc)) { tint_logf("[hid] hidInitialize rc=%#x", rc); return 0; }
    Result hrc = hidsysInitialize();
    daemon_hidsys_ok = R_SUCCEEDED(hrc);
    if (R_FAILED(hrc)) tint_logf("[hid] hidsysInitialize rc=%#x", hrc);

    static const HidNpadIdType ids[] = {
        HidNpadIdType_No1, HidNpadIdType_No2, HidNpadIdType_No3, HidNpadIdType_No4,
        HidNpadIdType_No5, HidNpadIdType_No6, HidNpadIdType_No7, HidNpadIdType_No8,
        HidNpadIdType_Handheld
    };
    Result prc = hidActivateNpadWithRevision(5);
    if (R_SUCCEEDED(prc)) prc = hidSetSupportedNpadStyleSet(HidNpadStyleSet_NpadStandard | HidNpadStyleTag_NpadSystemExt);
    if (R_SUCCEEDED(prc)) prc = hidSetSupportedNpadIdType(ids, sizeof(ids) / sizeof(ids[0]));

    Result rhome = R_SUCCEEDED(hrc) ? hidsysActivateHomeButton() : hrc;
    Result rslp  = R_SUCCEEDED(hrc) ? hidsysActivateSleepButton() : hrc;
    Result rcap  = R_SUCCEEDED(hrc) ? hidsysActivateCaptureButton() : hrc;
    // C (GameChat): activate hid:sys 181 with the aruid, then 503 to route C to us.
    if (R_SUCCEEDED(hrc)) {
        const u64 aruid = appletGetAppletResourceUserId();
        Result r181 = serviceDispatchIn(hidsysGetServiceSession(), 181, aruid, .in_send_pid = true);
        const struct { u8 permit; u8 pad[7]; u64 aruid; } in = { 1, {0,0,0,0,0,0,0}, aruid };
        Result r503 = serviceDispatchIn(hidsysGetServiceSession(), 503, in);
        tint_logf("[hid] C: activate181 rc=%#x setAruid503 rc=%#x aruid=%llu", r181, r503, (unsigned long long)aruid);
        const u8* mem = (const u8*)hidGetSharedmemAddr();
        u32 hdr = 0;
        if (mem) memcpy(&hdr, mem + 0x3E000, 4);
        tint_logf("[hid] C: sharedmem=%p hdr@0x3E000=%u", mem, (unsigned)hdr);
    }
    Result rtch  = hidSetTouchScreenOutputRanges(1920, 1080);
    hidInitializeTouchScreen();
    daemon_hid_ok = 1;
    tint_logf("[hid] init: pad=%#x home=%#x sleep=%#x cap=%#x touch_range=%#x",
              prc, rhome, rslp, rcap, rtch);
    return 1;
}

static void daemon_hid_exit(void) {
    if (daemon_hidsys_ok) { hidsysExit(); daemon_hidsys_ok = 0; }
    if (daemon_hid_ok)    { hidExit();    daemon_hid_ok = 0; }
}

static void read_sys_buttons(int* home, int* power, int* b, int* a, int* touching, int* tx, int* ty, int* cap) {
    *home = *power = *b = *a = *touching = *cap = 0;
    *tx = *ty = 0;
    if (!daemon_hid_ok) return;

    HidHomeButtonState hb;
    if (hidGetHomeButtonStates(&hb, 1) == 1 && hb.buttons != 0) *home = 1;

    HidSleepButtonState sb;
    if (hidGetSleepButtonStates(&sb, 1) == 1 && sb.buttons != 0) *power = 1;

    HidCaptureButtonState cb;
    if (hidGetCaptureButtonStates(&cb, 1) == 1 && cb.buttons != 0) *cap = 1;

    static const HidNpadIdType ids[] = {
        HidNpadIdType_No1, HidNpadIdType_No2, HidNpadIdType_No3, HidNpadIdType_No4,
        HidNpadIdType_No5, HidNpadIdType_No6, HidNpadIdType_No7, HidNpadIdType_No8,
        HidNpadIdType_Handheld
    };
    for (size_t i = 0; i < sizeof(ids) / sizeof(ids[0]); i++) {
        HidNpadSystemExtState st;
        if (hidGetNpadStatesSystemExt(ids[i], &st, 1) == 1 &&
            (st.attributes & HidNpadAttribute_IsConnected) != 0 &&
            (st.buttons & (HidNpadButton_B | HidNpadButton_A)) != 0) {
            if (st.buttons & HidNpadButton_B) *b = 1;
            if (st.buttons & HidNpadButton_A) *a = 1;
        }
    }

    HidTouchScreenState ts;
    if (hidGetTouchScreenStates(&ts, 1) == 1 && ts.count > 0) {
        *touching = 1;
        // Output range is 1920x1080; convert X to 0..1280 (x*2/3 exact).
        int x = ((int)ts.touches[0].x * 2) / 3;
        int y = ((int)ts.touches[0].y * 2) / 3;
        if (x < 0) x = 0;
        if (x > 1280) x = 1280;
        if (y < 0) y = 0;
        if (y > 720) y = 720;
        *tx = x; *ty = y;
    }
}

// Full current HidNpadButton bitmask across all pads (used for the Ultrahand combo).
static u64 read_all_buttons(void) {
    if (!daemon_hid_ok) return 0;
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

static int s_pdm_open = 0;
static void poll_play_log(SysGate* gate) {
    static s32 s_last_seen = -1;
    static u32 s_empty = 0;
    if (R_FAILED(pdmqryInitialize())) return;   // stay in current (initial: hidden) state
    s_pdm_open = 1;

    s32 total = 0, first = 0, last = 0;
    if (R_FAILED(pdmqryGetAvailablePlayEventRange(&total, &first, &last)) || total <= 0 ||
        last == s_last_seen) {
        pdmqryExit();
        s_pdm_open = 0;
        return;
    }

    PdmPlayEvent ev[16];
    const int is_first = (s_last_seen < 0 || last < s_last_seen);
    s32 next = is_first ? last - 63
                        : ((s_last_seen + 1 > last - 63) ? s_last_seen + 1 : last - 63);
    if (next < first) next = first;

    // sys_gate_event carries asleep/game_in_front across polls in gate itself:
    // only a Power(2)/Power(3) sets asleep=1 and only an applet InFocus clears it.
    // On the very first replay we start from unlocked (like libtesla lockScreenUp)
    // and fold the replayed entries in chronological order, so a sleep with no
    // subsequent InFocus leaves asleep=1 and a normal session leaves asleep=0.
    if (is_first) { gate->asleep = 0; gate->game_in_front = 0; }

    while (next <= last) {
        s32 n = 0;
        if (R_FAILED(pdmqryQueryPlayEvent(next, ev, 16, &n))) break;
        if (n <= 0) {
            if (++s_empty >= 10) { s_empty = 0; s_last_seen = last; }
            break;
        }
        s_empty = 0;
        if (n > last - next + 1) n = last - next + 1;
        for (s32 i = 0; i < n; ++i) {
            const PdmPlayEvent* e = &ev[i];
            const u64 prog = ((u64)e->event_data.applet.program_id[0] << 32) |
                             (u64)e->event_data.applet.program_id[1];
            const uint8_t ev_code = (e->play_event_type == PdmPlayEventType_PowerStateChange)
                                  ? e->event_data.power_state_change.value
                                  : e->event_data.applet.event_type;

            const int is_applet = (e->play_event_type == PdmPlayEventType_Applet);
            sys_gate_event(gate, tint_now_ms(),
                           (uint64_t)(e->timestamp_user > 0 ? (u64)e->timestamp_user : 0),
                           e->play_event_type, ev_code,
                           is_applet ? e->event_data.applet.applet_id : 0,
                           is_applet ? prog : 0);
        }
        next += n;
        s_last_seen = next - 1;    // only what was actually read counts as seen
    }

    // Startup game-in-front: if no application focus event was in the last 64
    // entries, look back up to 512 entries for the newest non-Launch application
    // event (OutOfFocus -> HOME, InFocus -> game).
    if (is_first && !gate->game_in_front) {
        for (s32 back = 64; back < 512; back += 64) {
            s32 from = last - back - 15;
            if (from < first) from = first;
            s32 n = 0;
            if (R_FAILED(pdmqryQueryPlayEvent(from, ev, 16, &n)) || n <= 0) break;
            int decided = 0;
            for (s32 i = n - 1; i >= 0; --i) {
                if (ev[i].play_event_type == PdmPlayEventType_Applet &&
                    ev[i].event_data.applet.applet_id == AppletId_application &&
                    ev[i].event_data.applet.event_type != PdmAppletEventType_Launch) {
                    gate->game_in_front = (ev[i].event_data.applet.event_type == PdmAppletEventType_InFocus);
                    decided = 1;
                    break;
                }
            }
            if (decided || from <= first) break;
        }
    }

    static int s_last_logged_lock = -1;
    if (s_last_logged_lock != gate->asleep) {
        s_last_logged_lock = gate->asleep;
        tint_logf("[daemon] play-log lock state -> %s (tint %s)",
                  gate->asleep ? "LOCKED/ASLEEP" : "UNLOCKED",
                  gate->asleep ? "OFF" : "allowed");
    }

    pdmqryExit();
    s_pdm_open = 0;
}

static SysGate g_gate;
static int     g_gate_inited = 0;

static void close_pdm(void) {
    if (s_pdm_open) { pdmqryExit(); s_pdm_open = 0; }
}

// ------------------------------------------------------------------ volume OSD
// While our 0x8001 m2 session is enabled it replaces system composition, hiding
// the stock 'System Speakers' volume OSD. Detect volume changes (read-only audctl
// polling, plus optional read-only GPIO pad edges for presses at min/max volume)
// and temporarily stand m2 down so system composition renders the stock OSD.
static int      s_audctl_ok = 0;
static int      s_audctl_tried = 0;
static int      s_vol_hash_valid = 0;
static uint32_t s_vol_hash = 0;
static int      s_gpio_ok = 0;
static int      s_gpio_tried = 0;
static GpioPadSession s_gpio_up, s_gpio_dn;
static int      s_gpio_up_open = 0, s_gpio_dn_open = 0;
static int      s_gpio_up_val = -1, s_gpio_dn_val = -1;

static void volume_poll_init(void) {
    if (!s_audctl_tried) {
        s_audctl_tried = 1;
        Result rc = audctlInitialize();
        s_audctl_ok = R_SUCCEEDED(rc) ? 1 : 0;
        tint_logf("[gate] audctl init rc=%#x (%s)", rc, s_audctl_ok ? "volume OSD auto-hide via volume poll" : "audctl unavailable");
    }
    if (!s_gpio_tried) {
        s_gpio_tried = 1;
        // Read-only GPIO open only: never SetDirection / SetValue / SetInterrupt*.
        if (R_SUCCEEDED(gpioInitialize())) {
            Result r1 = gpioOpenSession(&s_gpio_up, GpioPadName_ButtonVolUp);
            s_gpio_up_open = R_SUCCEEDED(r1) ? 1 : 0;
            Result r2 = R_SUCCEEDED(r1) ? gpioOpenSession(&s_gpio_dn, GpioPadName_ButtonVolDown) : r1;
            s_gpio_dn_open = R_SUCCEEDED(r2) ? 1 : 0;
            if (s_gpio_up_open && s_gpio_dn_open) {
                GpioValue vu = GpioValue_Low, vd = GpioValue_Low;
                if (R_SUCCEEDED(gpioPadGetValue(&s_gpio_up, &vu)) &&
                    R_SUCCEEDED(gpioPadGetValue(&s_gpio_dn, &vd))) {
                    s_gpio_ok = 1;
                    s_gpio_up_val = (int)vu;
                    s_gpio_dn_val = (int)vd;
                }
            }
            if (!s_gpio_ok) {
                if (s_gpio_dn_open) { gpioPadClose(&s_gpio_dn); s_gpio_dn_open = 0; }
                if (s_gpio_up_open) { gpioPadClose(&s_gpio_up); s_gpio_up_open = 0; }
            }
            tint_logf("[gate] gpio vol keys read-only %s (r1=%#x r2=%#x)", s_gpio_ok ? "OK" : "unavailable", r1, r2);
        }
    }
}

static void volume_poll_exit(void) {
    if (s_gpio_dn_open) { gpioPadClose(&s_gpio_dn); s_gpio_dn_open = 0; }
    if (s_gpio_up_open) { gpioPadClose(&s_gpio_up); s_gpio_up_open = 0; }
    s_gpio_ok = 0;
    if (s_audctl_ok) { audctlExit(); s_audctl_ok = 0; }
    s_audctl_tried = 0;
    s_gpio_tried = 0;
}

static void poll_volume_osd(uint64_t now_ms) {
    volume_poll_init();
    uint32_t h = 2166136261u;
    if (s_audctl_ok) {
        AudioTarget def_t = AudioTarget_Speaker;
        if (R_SUCCEEDED(audctlGetDefaultTarget(&def_t))) h = (h ^ (uint32_t)def_t) * 16777619u;
        static const AudioTarget targets[3] = { AudioTarget_Speaker, AudioTarget_Headphone, AudioTarget_Tv };
        int any_ok = 0;
        for (int i = 0; i < 3; i++) {
            s32 vol = 0;
            bool mute = false;
            if (R_SUCCEEDED(audctlGetTargetVolume(&vol, targets[i]))) { h = (h ^ (uint32_t)(vol + 128)) * 16777619u; any_ok = 1; }
            if (R_SUCCEEDED(audctlIsTargetMute(&mute, targets[i]))) { h = (h ^ (mute ? 0x55u : 0xaau)) * 16777619u; any_ok = 1; }
        }
        if (any_ok) {
            if (s_vol_hash_valid && h != s_vol_hash) {
                sys_gate_notify_volume(&g_gate, now_ms);
                tint_logf("[gate] volume state changed -> tint OFF for %ums (stock volume OSD)", (unsigned)SYS_GATE_VOLUME_HIDE_MS);
            }
            s_vol_hash = h;
            s_vol_hash_valid = 1;
        }
    }
    if (s_gpio_ok) {
        GpioValue vu = GpioValue_Low, vd = GpioValue_Low;
        if (R_SUCCEEDED(gpioPadGetValue(&s_gpio_up, &vu)) &&
            R_SUCCEEDED(gpioPadGetValue(&s_gpio_dn, &vd))) {
            int u = (int)vu, d = (int)vd;
            if ((s_gpio_up_val >= 0 && u != s_gpio_up_val) || (s_gpio_dn_val >= 0 && d != s_gpio_dn_val)) {
                sys_gate_notify_volume(&g_gate, now_ms);
                tint_logf("[gate] physical volume key edge -> tint OFF for %ums (stock volume OSD)", (unsigned)SYS_GATE_VOLUME_HIDE_MS);
            }
            s_gpio_up_val = u;
            s_gpio_dn_val = d;
        }
    }
}

static void gate_step_once(void) {
    if (!g_gate_inited) {
        sys_gate_init(&g_gate);
        daemon_hid_init();
        g_gate_inited = 1;
    }
    poll_play_log(&g_gate);
    int home = 0, power = 0, b = 0, a = 0, touching = 0, tx = 0, ty = 0, cap = 0;
    read_sys_buttons(&home, &power, &b, &a, &touching, &tx, &ty, &cap);
    const u64 now = tint_now_ms();
    sys_gate_poll(&g_gate, now, tint_wall_ms() / 1000ULL, home, power, b, touching, tx, ty, cap, a);
    poll_volume_osd(now);

    static u64 s_prev_flags = 0xffffffffffffffffULL;
    const u64 flags = (u64)(sys_gate_allow(&g_gate, now) ? 1 : 0)
                    | (u64)(g_gate.asleep ? 2 : 0)
                    | (u64)(g_gate.sysmenu_open ? 4 : 0)
                    | (u64)(g_gate.game_in_front ? 8 : 0);
    if (s_prev_flags != 0xffffffffffffffffULL && flags != s_prev_flags) {
        tint_logf("[gate] allow=%d lock=%d qs=%d game_front=%d (home=%d pwr=%d b=%d touch=%d)",
                  (int)(flags & 1), (int)((flags >> 1) & 1), (int)((flags >> 2) & 1),
                  (int)((flags >> 3) & 1), home, power, b, touching);
    }
    s_prev_flags = flags;
}

static void gate_shutdown(void) {
    close_pdm();
    volume_poll_exit();
    if (g_gate_inited) { daemon_hid_exit(); g_gate_inited = 0; }
}

// The PID whose framebuffer should be UNDER the tint right now.
static u64 in_front_pid(u64* game_out, int* game_focus_out, int game_in_front) {
    static u64 last_app = 0;
    static u64 app_seen_ms = 0;
    const u64 now = tint_now_ms();

    u64 g = game_pid();
    if (g) app_seen_ms = now;
    else if (last_app && now - app_seen_ms < 1000) g = last_app;   // hysteresis
    last_app = g;

    const int gf = (g != 0) && game_in_front;
    if (game_out) *game_out = g;
    if (game_focus_out) *game_focus_out = gf;
    if (gf) return g;
    const u64 h = home_pid();
    return h ? h : g;
}

// ------------------------------------------------------------------ log
static char g_log_path[64];
static void plugin_log_line(const char* line) {
    if (!g_log_path[0]) return;
    FILE* f = fopen(g_log_path, "a");
    if (!f) return;
    fprintf(f, "%s\n", line);
    fclose(f);          // closed every line: readers never see a locked file
}

// ------------------------------------------------------------------ plugin
struct Plugin {
    Vi2Overlay ov;
    int ov_up;            // overlay initialized and not yet torn down
    int showing;          // the tint is currently composited
    u64 behind_pid;       // screen0 currently routed to this PID
};

static void teardown_overlay(Plugin* p) {
    if (!p->ov_up) return;
    vi2_overlay_remove_from_screen(&p->ov);   // m2 OFF first: screens back to system
    vi2_overlay_shutdown(&p->ov);             // idempotent; frees everything
    p->ov_up = 0;
    p->showing = 0;
    p->behind_pid = 0;
}

// Open the overlay on demand. Returns 1 once vi2:v is held and the layer is ready.
static int ensure_overlay_up(Plugin* p) {
    if (p->ov_up) return 1;
    Result rc = vi2_overlay_init(&p->ov);
    if (R_FAILED(rc)) {
        // 0x1872 / 0x615: still held by the loader (we just asked it to exit) -- keep waiting.
        static int s_wait_log = 0;
        if ((s_wait_log++ % 10) == 0)
            tint_logf("[daemon] waiting for vi2:v (rc=%#x)", rc);
        return 0;
    }
    p->ov_up = 1;
    tint_logf("[daemon] vi2:v acquired (overlay up, m2 OFF)");
    return 1;
}

// Release the overlay completely (m2 OFF, layer empty, session closed) without exiting the daemon.
static void release_overlay(Plugin* p) {
    if (!p->ov_up) return;
    teardown_overlay(p);   // m2 OFF first, then vi2_overlay_shutdown (closes vi2:v)
    tint_logf("[daemon] vi2:v released");
}

// Remove the tint from the screen completely (keep the overlay allocated so a
// later re-enable is instant).  m2 goes OFF, the layer is emptied, screen1 is
// unrouted from us.
static void hide_tint(Plugin* p, const char* why) {
    if (!p->ov_up) return;
    if (!p->showing) return;
    vi2_overlay_remove_from_screen(&p->ov);
    p->showing = 0;
    p->behind_pid = 0;
    tint_logf("[daemon] tint hidden (%s): m2 OFF, layer empty, screen1 unrouted", why);
}

// Show / refresh the tint.  Returns 0 on success.
static int show_tint(Plugin* p, u8 floor_v, u8 a8, u64 behind) {
    if (!p->ov_up) return -1;
    if (!p->showing) {
        int rc = vi2_overlay_show_uniform(&p->ov, floor_v, a8, behind);
        if (rc != 0) { tint_logf("[daemon] show_tint failed"); return -1; }
        p->showing = 1;
        p->behind_pid = behind;
        return 0;
    }
    // Already showing: only re-target screen0 when the front PID changed.
    if (behind != 0 && behind != p->behind_pid) {
        vi2_overlay_set_behind(&p->ov, behind);
        p->behind_pid = behind;
    }
    return 0;
}

// Repaint the tint at new A/F values while showing.
static void apply_values(Plugin* p, u8 floor_v, u8 a8) {
    if (!p->ov_up) return;
    vi2_overlay_apply_uniform(&p->ov, floor_v, a8);
}

// Exit request from HEN (Stop/Restart button) -> clean teardown + exit.
// Trivial handler: we publish no commands of our own; the service exists so
// HEN can reach us (list us, and deliver Stop/Restart as a clean exit).
static Result svc_handler(u32 cmd, const void* in, size_t in_sz, void* out,
                          size_t* out_sz, void* ctx) {
    (void)in; (void)in_sz; (void)out; (void)ctx;
    switch (cmd) {
        case 0:                             // ping -> version
            if (out_sz) *out_sz = 0;
            return 0;
        default:
            return MAKERESULT(Module_Libnx, LibnxError_NotFound);
    }
}

static Plugin* g_plugin = NULL;

static int plugin_work(void* ctx) {
    Handle* ready_control = (Handle*)ctx;
    Handle ready = ready_control[0];
    Handle control = ready_control[1];

    // Signal ready BEFORE touching the overlay so boot is never blocked.
    svcSignalEvent(ready);

    PluginService svc;
    memset(&svc, 0, sizeof(svc));
    Handle exit_event = INVALID_HANDLE;

    // SD card through HEN's fs_root (never fsInitialize: it domain-converts
    // HEN's shared fsp-srv override).  Retry briefly; never block boot.
    // This MUST happen before pluginServiceStart: the service threads use the
    // bootstrap's control session, and the FS root is borrowed from the same
    // bootstrap - starting the service first broke the SD mount.
    if (!sd_mount_via_fs_root()) {
        for (int i = 0; i < 5 && !sd_mount_via_fs_root(); i++) svcSleepThread(1000000000LL);
    }
    // Log via append-and-close per line so ftpd/sshd can read the file while
    // the plugin runs (a FILE* held open blocks readers on this FS).
    if (g_sd_mounted) {
        FILE* probe = fopen(PATH_DAEMON_LOG, "w");
        if (probe) { fclose(probe); snprintf(g_log_path, sizeof(g_log_path), "%s", PATH_DAEMON_LOG); }
        tint_log_set_hook(plugin_log_line);
    }

    // SD is mounted now: try to obtain an aruid by mapping an NRO (must run after SD is up).
    // DISABLED: ldrRoLoadNro requires an NRR-signed NRO and page-aligned buffers, and mapping
    // alone doesn't register an aruid (only entering the NRO does). This approach faults the
    // daemon. Reverted to the plain plugin + configured combo hand-off.
    // try_aruid_via_nro();
    tint_logf("[daemon] %s.nso starting (warm-tint overlay holder)", DAEMON_NAME);

    const char* kill_path = NULL;
    if (g_sd_mounted && tint_kill_file_present(&kill_path)) {
        tint_logf("[daemon] STOP file present at %s: exiting without opening overlay", kill_path);
        if (svc.started) pluginServiceStop(&svc);
        sd_unmount();
        return 0;
    }

    Plugin p;
    memset(&p, 0, sizeof(p));
    g_plugin = &p;
    // NOTE: we deliberately do NOT open vi2:v here. The daemon runs persistently from boot and
    // idles WITHOUT holding the grvisor session, so Ultrahand (or any other overlay) is free to
    // own it. We only open vi2:v when a tint is requested (TINT_REQUESTED flag from the Ultrahand
    // overlay), and we release it again on the Ultrahand combo. The overlay is opened on demand
    // inside the main loop (see ensure_overlay_up / release_overlay below).
    p.ov_up = 0;

    // Now that the overlay and SD are up, publish the control service so HEN
    // lists us and Stop/Restart become a clean exit (instead of
    // pmshellTerminateProcess, which would leave the overlay composited).
    Result rcs = pluginServiceStart(&svc, control, svc_handler, NULL);
    if (R_SUCCEEDED(rcs)) {
        Result rce = pluginServiceAcceptExit(&svc, &exit_event);
        if (R_FAILED(rce)) tint_logf("[daemon] AcceptExit rc=%#x (HEN Stop will force-kill)", rce);
        else tint_logf("[daemon] control service up (HEN Stop -> clean exit)");
    } else {
        tint_logf("[daemon] PluginServiceStart rc=%#x (not listed by HEN; Stop will force-kill)", rcs);
    }

    if (!g_sd_mounted) {
        // No SD: no config (no consent for any tint values) and no STOP file.
        // Stay idle with the overlay hidden rather than tinting blind.
        tint_logf("[daemon] WARNING: no SD card - running idle (tint hidden); HEN Stop to end");
    }

    const u64 t_start = tint_now_ms();
    g_uh_combo = read_uh_combo();
    tint_logf("[handoff] Ultrahand open combo mask = %#llx (hold to return to Ultrahand)", (unsigned long long)g_uh_combo);
    int autostop_sec = -1;
    u64 last_key = 0xFFFF;
    int focus_tick = 0;
    u64 behind = 0;
    int ui_was = -1;
    const char* exit_reason = NULL;

    for (;;) {
        svcSleepThread(TICK_NS);

        // 1) Controller-free kill switch, every tick.
        kill_path = NULL;
        if (g_sd_mounted && tint_kill_file_present(&kill_path)) {
            tint_logf("[daemon] STOP file at %s: full teardown and exit", kill_path);
            exit_reason = "STOP file";
            break;
        }
        // 2) HEN Stop/Restart: the service signals this event.
        if (exit_event != INVALID_HANDLE && R_SUCCEEDED(waitSingleHandle(exit_event, 0))) {
            tint_logf("[daemon] HEN exit request: teardown and exit");
            exit_reason = "HEN stop";
            break;
        }

        // 2b) Ultrahand open combo: release vi2:v and hand the screen back to Ultrahand.
        if (g_uh_combo && !g_uh_handoff_done) {
            const u64 held = read_all_buttons();
            if ((held & g_uh_combo) == g_uh_combo) {
                tint_logf("[handoff] Ultrahand combo held (%#llx): releasing vi2:v and starting nx-ovlloader", (unsigned long long)held);
                g_uh_handoff_done = 1;
                g_tint_wanted = 0;
                release_overlay(&p);     // free the session for the loader to re-open
                gate_shutdown();
                start_ultrahand();
                if (svc.started) pluginServiceStop(&svc);
                sd_unmount();
                return 0;
            }
        }

        // 2c) Tint requested by the Ultrahand overlay: kill the loader (a different process, so
        // ForceStop is safe) and take vi2:v for ourselves. The daemon then tints until the combo.
        if (tint_requested()) {
            clear_tint_request();
            g_tint_wanted = 1;
            tint_logf("[handoff] tint requested by Ultrahand overlay: ForceStop nx-ovlloader");
            kill_ultrahand_loader();
            // ensure_overlay_up below will wait for the session to actually free.
        }

        const u64 now = tint_now_ms();

        TintConfig cfg;
        if (g_sd_mounted && tint_config_load(&cfg)) { /* ok */ } else { tint_config_defaults(&cfg); }

        if (autostop_sec < 0) autostop_sec = cfg.autostop_sec;
        else if (cfg.autostop_sec != autostop_sec) autostop_sec = cfg.autostop_sec;

        // 3) Hard wall-clock auto-stop from process start (0 = disabled).
        if (autostop_sec > 0 && (now - t_start) >= (u64)autostop_sec * 1000ULL) {
            tint_logf("[daemon] auto-stop %d s reached: teardown and exit", autostop_sec);
            exit_reason = "auto-stop";
            break;
        }

        // 4) Gate step (lock/sleep, quick settings, power menu, screenshot).
        gate_step_once();
        const int gate_allow = sys_gate_allow(&g_gate, now);
        const int asleep     = g_gate.asleep;
        const int qs_open    = g_gate.sysmenu_open;
        const int game_front = g_gate.game_in_front;

        const int ui_active = tint_config_ui_active(&cfg, tint_wall_ms());
        int ui_just = 0;
        if (ui_active != ui_was) {
            ui_just = 1;
            ui_was = ui_active;
            tint_logf("[daemon] config UI %s (live preview: tint stays on over the UI)", ui_active ? "DETECTED" : "gone");
        }

        // 5) Who is in front?  Refresh on front-state change, config UI change,
        //    or every 1 s (libtesla frontFromLog cadence).
        static int s_prev_gate_allow = 0;
        if (++focus_tick >= FOCUS_TICKS || ui_just || focus_tick == 1 || gate_allow != s_prev_gate_allow) {
            focus_tick = 0;
            s_prev_gate_allow = gate_allow;
            u64 g; int gf;
            const u64 front = in_front_pid(&g, &gf, game_front);
            if (front != 0 && front != behind) {
                behind = front;
                tint_logf("[daemon] front -> pid %llu (game=%llu focus_game=%d)", (unsigned long long)front, (unsigned long long)g, gf);
                if (p.showing) vi2_overlay_set_behind(&p.ov, behind);
            }
        }

        const int want = g_tint_wanted && cfg.enabled && g_sd_mounted && gate_allow;

        if (!want) {
            const char* why = !g_sd_mounted ? "no SD card" :
                              !cfg.enabled ? "disabled in config" :
                              asleep ? "lock screen / sleep (m2 off -> system owns screen)" :
                              qs_open ? "quick settings / power menu open" : "settling after menu/press";
            hide_tint(&p, why);
            continue;
        }

        // Open vi2:v on demand (only when we actually want to tint). If another holder still owns
        // it (the loader we just ForceStopped hasn't fully exited), ensure_overlay_up waits; we
        // skip this tick rather than fail.
        if (!ensure_overlay_up(&p)) continue;

        const u64 key = ((u64)(u32)cfg.a_pct << 8) | (u64)(u32)cfg.f;
        if (!p.showing) {
            // Re-resolve the front PID FRESH right before showing so screen0 is
            // never routed to a stale pre-sleep / pre-menu owner.
            u64 g; int gf;
            const u64 fresh_front = in_front_pid(&g, &gf, game_front);
            if (fresh_front != 0) {
                behind = fresh_front;
            }
            if (behind == 0) continue;    // no front PID yet: never route screen0 blind
            u8 a8 = (u8)((u32)cfg.a_pct * 255u / 100u);
            if (show_tint(&p, (u8)cfg.f, a8, behind) == 0) {
                last_key = key;
                tint_logf("[daemon] tint shown: A=%d%% F=%d (a8=%u) behind=%llu%s",
                          cfg.a_pct, cfg.f, a8, (unsigned long long)behind,
                          cfg.f == 0 ? " [F=0 pure dim, blacks preserved]" : "");
            }
        } else if (key != last_key) {
            last_key = key;
            u8 a8 = (u8)((u32)cfg.a_pct * 255u / 100u);
            apply_values(&p, (u8)cfg.f, a8);
            tint_logf("[daemon] tint updated: A=%d%% F=%d (a8=%u)", cfg.a_pct, cfg.f, a8);
        } else if (p.showing) {
            // Keep the layer fed: the display reads a picture only while frames
            // keep arriving; a single present leaves the layer empty (black
            // behind the route).  Cheap: re-present the already-painted buffer,
            // waiting for the display to hand a slot back first (bounded).
            for (int w = 0; w < 10 && vi2_overlay_next_free(&p.ov) == 0; w++)
                svcSleepThread(4000000LL);
            (void)vi2_overlay_present(&p.ov);
        }
    }

    teardown_overlay(&p);   // m2 OFF first: hands screen0/screen1 back to am/adraw
    gate_shutdown();        // release pdm:qry / hid / hidsys sessions before exit
    tint_logf("[daemon] overlay fully released (%s). Exiting process cleanly.", exit_reason ? exit_reason : "?");
    g_plugin = NULL;
    if (svc.started) pluginServiceStop(&svc);
    sd_unmount();
    return 0;
}

int main(void) {
    Handle ready = INVALID_HANDLE;
    Handle control = INVALID_HANDLE;
    Result rc = pluginRuntimeInitializeWithService(&ready, &control);
    if (R_FAILED(rc))
        return (int)rc;

    Handle pair[2] = { ready, control };
    int work_rc = pluginRunWithStack(plugin_work, pair, 0x20000);

    pluginRuntimeExit();
    return work_rc;
}
