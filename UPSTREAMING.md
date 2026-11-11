# Local changes on top of 12to11 r193

This branch is a local fork of 12to11 r193.  The history is split into small
commits so each change can be reviewed or cherry-picked independently.

Generated protocol sources (`*-v1.c`, `*-v1.h`, `xdg-shell.c`, `viewporter.c`,
`12to11-test.c`, etc.), Imake products (`Makefile`, `12to11._man`), and build
artifacts are not tracked.  `wayland-scanner` regenerates the protocol files
during the build; `./build.sh` performs a clean rebuild.

## Commit map (oldest first)

| Commit | Change | Files | Dependencies and notes |
| --- | --- | --- | --- |
| `ddb1bd0` | Ignore generated build files | `.gitignore` | Local build hygiene; not part of an upstream PR. |
| `0793796` | Fix an infinite loop in `FindProvider` | `drm_lease.c` | Independent bug fix. |
| `6b84c5a` | Always send pixel axis events and explicit axis sources | `seat.c` | Independent.  Fixes Brave's mouse-wheel handling; this is a behavior change for other clients. |
| `20fdaea` | Allow forcing dmabuf version 3 with `TWELVE_TO_ELEVEN_DMABUF_V3` | `dmabuf.c` | Independent experiment; local-only unless upstream wants the environment knob. |
| `63e5f41` | Fix an infinite loop in `SendUpdates` | `output.c` | Independent critical bug fix.  This is the Brave/12to11 freeze: `tem1` was advanced using `tem->next` instead of `tem1->next`. |
| `3240326` | Use the refresh rate of the window's output | `frame_clock.c`, `output.c`, `compositor.h` | Independent.  Adds `XLOutputGetRefreshForWindow()`; does not depend on `63e5f41`. |
| `6f4f55c` | Fix bounds with negative subsurfaces | `subcompositor.c` | Independent bug fix.  Clamps the subcompositor origin to the parent and fixes several `min_y`/`abs_y` comparisons that accidentally used x coordinates. |
| `a174126` | Add env-gated fullscreen geometry tracing | `subcompositor.c`, `xdg_surface.c`, `xdg_toplevel.c` | Local diagnostics only; not for upstream.  It defines `DebugFullscreenToplevel()`, so `47e5514` currently depends on it for its debug calls. |
| `0554cc5` | Fix fullscreen geometry | `xdg_toplevel.c` | Independent functional fix.  Its patch context was produced after the debug commit; strip debug context when preparing an upstream commit. |
| `47e5514` | Restore maximized state after fullscreen | `xdg_toplevel.c` | Functional part is independent, but the commit adds `DebugFullscreenToplevel()` calls and therefore depends on `a174126` to compile.  It also contains an independent state-comparison fix: `memcmp (&old, state, ...)`, not `memcmp (&old, &state, ...)`.  Split the `memcmp` fix into its own upstream commit and remove the debug calls. |
| `ea3b7a2` | Use a private Wayland socket name | `12to11.c` | Independent.  Stops 12to11 from creating `wayland-0`; likely local-only unless upstream accepts opt-in socket naming. |
| `0644933` | Do not scale the viewport source rectangle | `surface.c` | Independent bug fix; also required for correct fractional-scale viewports. |
| `bcacbae` | Use the per-surface factor for regions and damage | `surface.c` | Independent bug fix; also required for correct fractional-scale opaque/input regions and damage. |
| `de87b08` | Use bilinear filtering for fractional scaling | `picture_renderer.c` | Independent quality improvement; not required for correctness. |
| `dd22dc0` | Add `wp_fractional_scale_v1` support | `fractional-scale-v1.xml`, `fractional_scale.c`, `Imakefile`, `compositor.h`, `surface.c`, `12to11.c` | Feature.  Functionally depends on `0644933`, `bcacbae`, and `de87b08` for correct 1.1x rendering.  It advertises a hardcoded 1.1 (`FRACTIONAL_SCALE_120 132.0`); make the scale configurable or derive it from the output before upstreaming. |

## Dependency summary

* `0793796`, `6b84c5a`, `20fdaea`, `63e5f41`, `3240326`, `6f4f55c`,
  `ea3b7a2`, `0644933`, `bcacbae`, and `de87b08` are independent of the other
  functional commits.
* `0554cc5` and `47e5514` are both fullscreen changes in the same file.  The
  functional changes do not require each other, but they are easiest to review
  together.  `47e5514` has a compile-time dependency on the debug commit; remove
  the debug calls to make it independent.
* `dd22dc0` is the only feature with a real functional dependency chain:
  `0644933` (viewport) + `bcacbae` (regions/damage) + `de87b08` (filtering)
  should land before it for correct fractional scaling.
* `a174126` and `ddb1bd0` are local-only.  `20fdaea` and `ea3b7a2` are
  independent but may be rejected or asked to be opt-in upstream.

## Opinionated or environment-specific changes

These changes are useful here, but other users may not want the behavior.  They
need configuration, a protocol justification, or should stay local.

| Change | Why it may be unwanted | Suggested handling |
| --- | --- | --- |
| `dd22dc0` advertises a fixed 1.1 fractional scale for every surface | Hardcoded to this 106-DPI desktop; wrong for other DPI, mixed-DPI outputs, or clients that do not want fractional scaling.  It also sends `preferred_scale` only when the object is created, not when the surface moves between outputs. | Make the scale configurable or derive it per output; update `preferred_scale` on output changes. |
| `ea3b7a2` renames the socket to `wayland-12to11-N` | Clients and scripts that expect `wayland-0` will not find 12to11 unless they set `WAYLAND_DISPLAY`.  It also changes the default socket behavior for every user. | Add an explicit `--socket`/config option, or make the private name opt-in. |
| `0644933` stops scaling the viewport source rectangle | The viewporter protocol defines the source rectangle in surface-local coordinates (after buffer scale); the change treats it as buffer pixels because Chromium sends the full buffer size.  Other clients may send protocol-correct values and break. | Verify against the viewporter spec; if it is a Chromium workaround, make it conditional or fix the buffer-scale conversion instead. |
| `6b84c5a` always sends pixel `axis` events | Clients that support `axis_value120` lose high-resolution wheel information; the old code used value120 where available. | Send pixel events only for devices without a usable source, or send both where appropriate. |
| `47e5514` retries the maximize request 20 times at 50 ms | A one-second retry loop is an xfwm4 workaround and can fight window managers that intentionally clear the maximized state. | Keep local, or gate it behind a WM-specific check/option. |
| `de87b08` sets `FilterBilinear` on every picture | It changes filtering for all buffers, not only fractional-scaled ones; it can add cost and is a global rendering behavior change. | Apply bilinear only when the surface factor is fractional or the picture is actually scaled. |
| `3240326` chooses the refresh rate once, at frame-clock creation | The window is often at 0,0 when the clock is created, so it usually picks the primary output; moving to another monitor keeps the old pacing. | Update the refresh when the surface enters a different output, or use the surface's current output. |
| `0554cc5` skips GTK frame extents while fullscreen | Likely correct, but it is a client-side-decoration/WM interaction change that other WMs may handle differently. | Keep as a bug fix, but mention the WM behavior in the commit message. |
| `6f4f55c` clamps the subcompositor origin to 0 | Protocol-correct for clipping subsurfaces, but it changes bounds for clients that intentionally position children outside the parent. | Keep; it is a general correctness fix. |
| `20fdaea` forces dmabuf v3 through an environment variable | Undocumented local experiment; forcing v3 for every client can hide or change dmabuf feedback behavior. | Keep local unless upstream wants a supported compatibility option. |
| `a174126` adds env-gated debug logging | Noisy diagnostics, not a feature; it also creates a compile dependency for `47e5514`. | Do not upstream; remove its calls when preparing the fullscreen PR. |
| `ddb1bd0` ignores generated files | Build-system-specific; harmless, but not a 12to11 behavior change. | Keep local or upstream separately as build hygiene. |

## Suggested upstream PR split

1. **Infinite-loop fixes:** `0793796` + `63e5f41`.
2. **Negative subsurface bounds:** `6f4f55c`.
3. **Per-output frame clock:** `3240326`.
4. **Mouse-wheel axis events:** `6b84c5a`.
5. **Fullscreen state:** `0554cc5` + `47e5514`, with the `memcmp` fix split out
   and the debug calls removed.
6. **Fractional scale:** `0644933` + `bcacbae` + `de87b08` + `dd22dc0`, after
   making the preferred scale configurable.
7. **Private socket:** `ea3b7a2`, if upstream wants it.

Local-only changes: `ddb1bd0`, `a174126`, and `20fdaea`.  `ea3b7a2` may also
belong here depending on upstream feedback.
