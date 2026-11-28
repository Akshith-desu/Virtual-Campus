# Known input issues

Found by reading the code (2026-11-28).

**Status (branch `fix/input-issues`):**
- Fixed: 1-9, 11, and 13 (13 by documenting that Tab frees the mouse for the minimap).
- Not changed: 10 is intended (documented as "Q/E snap turn in VR"). 12 is left as is because
  the panel already has a "Field of view" slider to reset it.
- Validation: the phone touch fixes (1-4) pass a Node harness that runs the real page script
  against stub touch events. Esc (6, 7) was checked with synthetic key presses on the built app:
  one Esc no longer quits, two quick ones do. The old build quit on one. Still untested: 5, 8, 9,
  11, and the touch fixes on a real phone.

## Phone VR touch controls (`src/PhoneVR.h`, phone page JS)

1. **Walking can get stuck on.** There is no `touchcancel` handler (`PhoneVR.h:361`). If the
   browser cancels a touch (system gesture, notification, leaving fullscreen), `walk` stays true
   and the phone keeps sending `w=1`. The player keeps walking until the next tap.
   Fix: `document.addEventListener('touchcancel', () => walk = false);`
2. **Dragging lurches you forward (drag-to-look mode only).** `touchstart` sets `walk=true`, and
   only the first `touchmove` clears it (`PhoneVR.h:358-360`). Each drag sends `w=1` for a frame
   or two before it starts to turn the view.
3. **Lifting one finger stops walking.** `touchend` sets `walk=false` even when other fingers are
   still down. Fix: `walk = e.touches.length > 0`.
4. **Double-tap misfires.** The second tap of a double-tap also starts a short walk. A two-finger
   touch (two `touchstart`s within 300 ms) counts as a double-tap and re-centres the view
   (`PhoneVR.h:356-357`).
5. **The PC panel can block phone walking.** The phone walk input (`main.cpp:596`) sits inside the
   `!ImGui::GetIO().WantCaptureKeyboard` check (`main.cpp:589`). While a widget in the PC panel is
   active, holding the phone screen does nothing. Fix: move the phone line out of that check.

## Keyboard (`src/main.cpp`)

6. **Esc in a text field quits the app.** In `onKey`, Esc is handled before the
   `if (typing) return;` check (`main.cpp:266-272`). With the mouse released and an ImGui text
   field focused, Esc closes the window instead of leaving the field.
7. **Esc quits with no confirmation.** In walk mode, the first Esc releases the mouse and the
   second one exits (`main.cpp:269`). Pressing Esc twice to "make sure" closes the app.
8. **Only Left Shift runs.** `main.cpp:595` checks `GLFW_KEY_LEFT_SHIFT` only. Right Shift does
   nothing.
9. **No arrow-key movement.** Only WASD moves (`main.cpp:591-594`). This is an accessibility gap.
10. **Q/E snap turn only works in VR.** It needs stereo or the phone headset (`main.cpp:256-257`).
    In normal walk mode, Q/E do nothing and nothing says so. This may be intended.

## Mouse (`src/main.cpp`, `src/Camera.h`)

11. **Right-drag orbit can get stuck.** `onMouseButton` returns early when
    `ImGui::GetIO().WantCaptureMouse` is true (`main.cpp:204`), before it updates `rightDragging`.
    If you press the right button over the scene and release it over the panel, `rightDragging`
    stays true. The orbit camera then keeps rotating on mouse move with no button held, until the
    next right click in the scene. Fix: update `rightDragging` on release before the ImGui check.
12. **Scroll zoom in walk mode carries over.** Scroll in walk/tour changes `fov` (`Camera.h:85`).
    Orbit mode uses the same `fov`, so a zoomed-in walk view stays zoomed after switching with
    `C`. There is no key to reset it.
13. **The minimap needs the mouse released first.** While the mouse is captured in walk mode, the
    cursor is hidden and minimap clicks are ignored (`main.cpp:209`). You must press Tab/Esc first,
    and the UI doesn't say so.
