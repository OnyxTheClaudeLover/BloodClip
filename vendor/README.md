Official Blood packages copied from github.com/anomalyco/blood at tag v0.0.28 (MIT, see LICENSE in the Blood repository
and THIRD-PARTY-NOTICES.md). Tests are removed. Changes made for BloodClip:

- `ui`: `RunDriver.begin/after_draw/abort` and `dispatch_prepare` are `pub`, so the app can own its event loop.
- `ui/step.blood`: `Scene.pane_info`, `pane_to`, `pane_wheel`, `step_focus`, `reveal` and `frames_shown`
  (with a counter in `ui/routing/routes.blood`), for a visible scrollbar and for
  Tab reaching controls that are scrolled out of view.
- `ui/slab/layout.blood`, `ui/slab/memo_layout.blood`, `ui/view.blood`: overlays accept a negative left inset (centered tooltips).
- `ui/win/shell_win.c`: hiding a window no longer stops its clock. App timers ride on it and never restarted, so an app hidden
  to the tray stopped responding. Hidden windows tick at 10 Hz.
- `ui/win/d3d12_win.c`: `ui_gpu_upload_image` also takes a shared texture handle, so video frames stay on the graphics card.
