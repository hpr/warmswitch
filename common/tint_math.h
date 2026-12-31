// tint_math.h - THE shared render math for warmtint.nro and redtint.nso.
//
// The vi2 compositor has no src*dst multiply blend mode (image_desc blend:
// 0 opaque, 1 straight alpha, 2 premultiplied) and the display CSC + regamma
// LUT are baked in the driver, so the ideal per-channel warm multiply
// R*0.82 G*0.48 B*0.40 (black->black, white->209,122,102) cannot run in
// hardware.  This module holds both sides of the tradeoff:
//
//   tint_apply_rgb      this NRO/plugin: out = (F,0,0) + dst*(1-A)
//   tint_ideal_multiply the goal, computed on the CPU for comparison only
//
// TRANSPARENCY INVARIANT: in tint mode every overlay pixel - including every
// readout glyph - carries exactly alpha A.  There is no opaque panel and no
// opaque readout background anywhere; the readout only redistributes the warm
// floor (brighter red glyphs) and the 1px drop shadow is pure-dim (0,0,0,A),
// i.e. exactly what the tint already does to that pixel.
#pragma once

#ifdef __cplusplus
extern "C" {
#endif

#include <switch.h>

// --- math -----------------------------------------------------------------
u8  tint_clamp8(int v);   // (in tint_common.c, re-exported here)

// This overlay's approximation at (F, A): out = (F,0,0) + dst*(1-A).
void tint_apply_rgb(u8 r, u8 g, u8 b, u8 floor_v, u8 a8,
                    u8* out_r, u8* out_g, u8* out_b);

// The ideal look: per-channel multiply 0.82 / 0.48 / 0.40 (white -> 209,122,102).
void tint_ideal_multiply(u8 r, u8 g, u8 b, u8* out_r, u8* out_g, u8* out_b);

// --- framebuffer primitives ----------------------------------------------
void tint_put_px(u8* buf, u32 pitch, u32 w, u32 h, u32 x, u32 y,
                 u8 r, u8 g, u8 b, u8 a);

void tint_fill_rect(u8* buf, u32 pitch, u32 w, u32 h, u32 x0, u32 y0,
                    u32 rw, u32 rh, u8 r, u8 g, u8 b, u8 a);

// The transparent warm-dim fill: every pixel (floor_v, 0, 0, a8).
void tint_fill_uniform(u8* buf, u32 pitch, u32 w, u32 h, u8 floor_v, u8 a8);

// 5x7 font (uppercase + digits + "= - . / : % + ( )").
const u8* tint_glyph_for(char c);
void tint_draw_text(u8* buf, u32 pitch, u32 w, u32 h, u32 x, u32 y, u32 scale,
                    const char* s, u8 r, u8 g, u8 b, u8 a);

// --- readouts -------------------------------------------------------------
// Transparent tint-mode readout: alpha IDENTICAL to the tint (a8), glyph
// pixels carry a brighter red floor, drop shadow is pure dim.  Never blocks
// content more than the tint itself.
void tint_draw_readout_soft(u8* buf, u32 pitch, u32 w, u32 h, u32 x, u32 y,
                            const char* line1, const char* line2,
                            u8 floor_v, u8 a8);

// Readout for an opaque reference card (white digits, thin black shadow).
void tint_draw_readout_solid(u8* buf, u32 pitch, u32 w, u32 h, u32 x, u32 y,
                             const char* line1, const char* line2);

#ifdef __cplusplus
}
#endif

// Small translucent-chip slider (label + bar). pct255 = 0..255 position.
// Draws a slider: label at (x, y), bar at (bar_x, y) with width bar_w.
void tint_draw_slider(u8* buf, u32 pitch, u32 w, u32 h, u32 x, u32 y,
                      u32 bar_x, u32 bar_w, u32 bar_h, const char* label, u32 pct255, int enabled);
