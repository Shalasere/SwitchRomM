# Controls

Current Nintendo-style mapping (code-level, see `source/input.cpp` and on-screen hints):
- D-Pad: navigate lists
- D-Pad Left/Right (ROMS view): cycle filter/sort
- A (right): Select / confirm
- B (bottom): Back
- Y (left): Open queue
- X (top): Start downloads (from queue)
- Minus: open ROM search keyboard (ROMS view)
- R: open Diagnostics (PLATFORMS view), refresh probe (DIAGNOSTICS view), toggle the burn-in screen (DOWNLOADING view)

While downloading, the burn-in screen also comes on by itself after 3 minutes without input; any button then just wakes the display.
- Plus / Start: Quit

Diagnostics launch is intentionally restricted to PLATFORMS to keep ROM footer controls uncluttered.

Mappings and UI hints are intended to stay in sync; if you change bindings in `source/input.cpp` or view gating in `source/app/input_router.cpp`, update these notes and footer hints accordingly.

## Account (0.3.0)

- Minus from Platforms/Diagnostics/Error: open Account (downloads must be idle).
- A: pair using browser approval; first launch asks for the server URL.
- Y: enter a dedicated token's 8-digit pairing code from RomM.
- X: sign out locally.
- L: edit/save the server URL (clear pending downloads first).
- B: cancel pairing and return to the library if one is loaded.
- Plus: exit.
