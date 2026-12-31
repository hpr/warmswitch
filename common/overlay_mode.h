// overlay_mode.h - input-driven transitions between WarmSwitch Tint's two modes.
// Kept UI-toolkit independent so the navigation can be tested on the host.
#pragma once

typedef enum {
    TintAction_None = 0,
    TintAction_EnterPure,       // config -> pure tint over the game
    TintAction_EnterConfig,     // pure -> config (Ultrahand combo)
    TintAction_ExitToUltrahand  // config -> Ultrahand main menu (B)
} TintOverlayAction;

// pure: nonzero in pure mode. uh_combo: Ultrahand combo currently held.
// apply_pressed/back_pressed: A/B edge (not held state).
static inline TintOverlayAction tint_overlay_action(int pure, int uh_combo,
                                                     int apply_pressed, int back_pressed) {
    if (pure) return uh_combo ? TintAction_EnterConfig : TintAction_None;
    if (apply_pressed) return TintAction_EnterPure;
    if (back_pressed) return TintAction_ExitToUltrahand;
    return TintAction_None;
}

// Config-mode-only actions (advanced settings toggle). Separate from tint_overlay_action
// so the pure/config transitions stay small; X toggles Advanced, nothing else does.
typedef enum {
    TintConfigAction_None = 0,
    TintConfigAction_ToggleAdvanced
} TintConfigAction;

static inline TintConfigAction tint_config_action(int x_pressed) {
    return x_pressed ? TintConfigAction_ToggleAdvanced : TintConfigAction_None;
}
