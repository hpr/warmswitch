# Why the C (GameChat) button can't drive WarmSwitch's persistent tint

Investigated on 2026-12-30 across ~15 on-console experiments (Switch 2, firmware 23.0.1, kaiHEN).

## Goal

Hold **C** to hand the display from the WarmSwitch daemon back to Ultrahand, the way Ultrahand
opens with a C hold. Wanted C as an alternative to the configured button combo.

## Finding

C and a persistent behind-the-game tint are **architecturally incompatible** on Switch 2.
This is a hardware/compositor constraint, not an engineering-effort limit.

### Two requirements, mutually exclusive

1. **Persistent tint while a game runs.** WarmSwitch's daemon owns the single `vi2:v`
   grvisor display session (selector 7) directly and paints the warm layer *behind* the game
   every frame. Only one process can hold that session (`rc=0x1872` if a second tries).
   The daemon is a **kaiHEN plugin NSO** — a bare sysmodule.

2. **Reading the C button.** C is routed to a process only through an **applet resource user
   id (aruid)**. A process gets an aruid by being an **NRO loaded via `ldr:ro`** (an `.ovl`
   / applet). A bare plugin NSO has **aruid = 0**, so `hid:sys 181` (ActivateCButton) and
   `hid:sys 503` (SetAruidInput) bind to nothing and the C LIFO at sharedmem `0x3E000` stays 0.

An `.ovl` (which *has* an aruid and can read C) can only composite its frame while it is the
**front-most overlay**. The moment it hides, libultrahand's host thread calls
`Vi2Surface::clearAndHide()` (`vi2_backend.cpp:4322`) and the game passes through untouched.
So an `.ovl` **cannot keep a tint on the game screen while closed** — the tint would only
appear while the WarmSwitch menu is open, defeating the purpose.

## Experiments tried (all confirmed on hardware)

| Approach | Result |
|---|---|
| Read C LIFO at `hidGetSharedmemAddr()+0x3E000` in the daemon | `hdr@0x3E000=0` — block never populated (aruid 0) |
| `hid:sys 181` + `503` activation with `appletGetAppletResourceUserId()` | returns aruid **0** in a plugin; C never routed |
| `AppletType_LibraryApplet` + `appletInitialize()` | `appletInitialize` **hangs** waiting to be shown — daemon never starts |
| `AppletType_None` + `appletInitialize()` | rc=0 but aruid **stays 0** — no applet proxy registered for a plugin |
| `ldrRoLoadNro` on the ctl NRO to register an aruid | **crashes** — needs NRR-signed NRO + page-aligned buffers, and mapping alone doesn't register an aruid (only *entering* does) |
| Full `.ovl` conversion | tint only while overlay is shown; `clearAndHide()` on hide removes it |

## How Ultrahand reads C (and why it doesn't transfer)

`nx-ovlloader` is a plugin that maps an `.ovl` into its own process via `ldrRoLoadNro`; that
NRO, entered as an applet, gives the **shared process** a real aruid. Its host thread reads C
and composites the overlay frame. This works for a *menu* overlay (front-most, shown on demand).
It does **not** work for a *persistent behind-game tint*, which needs direct vi2 ownership
without an applet session — the two can't coexist in one process.

## What works

The **configured button combo** (default `ZL+ZR+DDown`, read via `hidGetNpadStatesSystemExt`)
works while the daemon owns vi2, because ordinary npad buttons are visible to a sysmodule
**without** an applet session. That is the supported hand-off mechanism.

## Conclusion

No implementation provides both a persistent in-game tint and C-button control. Keep the
daemon + configured combo. If C is ever required, the only route is a front-most menu overlay
(tint-while-open), which is a different feature than the persistent tint.
