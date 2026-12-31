// Tests for WarmSwitch Tint's config/pure-mode input transitions.
#include <stdio.h>
#include "overlay_mode.h"

static int fails = 0;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); ++fails; } } while (0)

int main(void) {
    CHECK(tint_overlay_action(0, 0, 0, 0) == TintAction_None);
    CHECK(tint_overlay_action(0, 1, 0, 0) == TintAction_None); // combo in config is inert
    CHECK(tint_overlay_action(0, 0, 1, 0) == TintAction_EnterPure);
    CHECK(tint_overlay_action(0, 0, 0, 1) == TintAction_ExitToUltrahand);
    CHECK(tint_overlay_action(1, 1, 0, 0) == TintAction_EnterConfig);
    CHECK(tint_overlay_action(1, 0, 1, 0) == TintAction_None); // A stays with the game
    CHECK(tint_overlay_action(1, 0, 0, 1) == TintAction_None); // B stays with the game
    CHECK(tint_config_action(0) == TintConfigAction_None);
    CHECK(tint_config_action(1) == TintConfigAction_ToggleAdvanced);
    if (!fails) printf("test_overlay_mode: all checks passed\n");
    return fails != 0;
}
