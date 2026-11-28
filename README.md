# Brave with native pinch-to-zoom on XFCE/X11 (12to11)

This runs **Brave on the Wayland ozone backend** while staying inside your
normal **XFCE/X11** session, using [12to11] as a Wayland-to-X protocol
translator. Wayland windows appear as ordinary X windows managed by `xfwm4`.

The reason this exists: Chromium only handles touchpad **pinch gestures** on
the Wayland ozone backend. On pure X11 it ignores them, so you only get
discrete Ctrl+scroll page-zoom. This setup gives the real, smooth,
finger-tracking viewport zoom without switching desktop.

It also gives Brave a true **1.1x (110%) fractional display scale**, matching
the 106-DPI XFCE desktop, through a small `wp_fractional_scale_v1` patch added
to 12to11 (see below).

## How the pinch data flows

```
ELAN touchpad
   │  libinput (pinch: scale, rotation, delta)
   ▼
xf86-input-libinput 1.5.0
   │  XInput 2.4: XIGesturePinchBegin / Update / End
   ▼
Xorg 21.1  (XI 2.4)
   │  12to11 selects those events on its X window
   ▼
12to11  (Wayland server implemented as an X11 client)
   │  zwp_pointer_gestures_v1 v3
   │  zwp_pointer_gesture_pinch_v1.send_begin/update(scale, rotation)/end
   ▼
Brave --ozone-platform=wayland
   └─ smooth viewport re-render zoom
```

No libinput patching and no input multiplexer are involved: Xorg already
re-exposes libinput's gesture recognition through XInput 2.4.

## Fractional 1.1x scaling

Stock 12to11 only advertises an **integer** `wl_output.scale`, so Chromium
rounds 1.1 up to a 2x buffer and 12to11 then halves the window. This checkout
adds:

* `source/fractional-scale-v1.xml` — the standard protocol definition.
* `source/fractional_scale.c` — a `wp_fractional_scale_manager_v1` global that
  sends `preferred_scale(132)` (132/120 = 1.1) to every surface.
* `ApplyScale()` in `source/surface.c` multiplies the surface-to-X-window
  factor by the preferred fractional scale.
* `XLSurfaceApplyScale()` re-runs **all** scale-dependent state when the
  fractional object is created (`ApplyScale`, `ApplyInputRegion`,
  `ApplyOpaqueRegion`, `ApplyViewport`). Chromium sets its initial viewport
  before creating the fractional object; re-running only `ApplyScale` left
  the viewport at 1x, which is what produced the "small UI with a transparent
  right/bottom strip" look.
* `ApplyViewport()` leaves the client's source rectangle/crop in **buffer
  pixels** (Chromium sends the full buffer size, e.g. `1920x1038`) and only
  multiplies the **destination** by the scale factor. Scaling the source too
  produced a crop larger than the buffer (`2112x1141`), which blanked the
  window.
* `MaybeApplyTransform()` in `source/picture_renderer.c` sets a bilinear
  XRender filter; otherwise the fractional stretch uses nearest-neighbour and
  looks aliased.

The result is the same as a real fractional-scale compositor:

```
logical window   1200 x 800   (what Brave and the page see)
render buffer    1320 x 880   (1.1x, drawn at native resolution)
X11 window      1320 x 881   (1.1x on screen, crisp)
logical screen   1745 x  981   (12to11's configure_bounds)
devicePixelRatio  1.1
```

Do **not** add `--force-device-scale-factor=1.1` on top of this: the launcher
used to pass it, but with the fractional protocol active Chromium applies it a
second time and everything becomes 1.21x (a 1453x967 window). The launcher now
lets 12to11 advertise the scale.

The scale is hardcoded in `source/fractional_scale.c` as
`FRACTIONAL_SCALE_120 132.0`. To use a different factor, change that value
(`factor * 120`), rebuild, and restart 12to11.

## Layout

```
12to11-wayland-on-x11/
├── source/                    12to11 r193 source + build artifacts + patch
├── build.sh                   xmkmf + make
├── run-brave-wayland.sh       start 12to11 if needed, then launch Brave
├── brave-wayland-12to11.desktop   optional standalone menu entry
└── README.md
```

## Requirements

* Debian/Ubuntu, Xorg with XInput 2.4 (X server >= 21.1)
* `xserver-xorg-input-libinput` >= 1.2.0 (1.5.0 here)
* Brave/Chromium with the Wayland ozone backend (any recent version)
* `wayland-utils` (`wayland-info`) — used by the launcher to discover the
  12to11 socket
* X extensions: Composite, DRI3, MIT-SHM, Present, RANDR, SHAPE, XFIXES,
  XInputExtension (all present on this machine)

Build dependencies:

```sh
sudo apt install xutils-dev \
  libwayland-dev libwayland-bin libpixman-1-dev \
  libx11-dev libxext-dev libxrender-dev libxfixes-dev libx11-xcb-dev \
  libxcb1-dev libxcb-shm0-dev libxcb-dri3-dev libxcb-present-dev \
  libxcb-sync-dev libxcb-xfixes0-dev libxcb-shape0-dev libxcb-randr0-dev \
  libxshmfence-dev libdrm-dev \
  libxrandr-dev libxpresent-dev libxi-dev libxkbfile-dev \
  libegl-dev libgles-dev
```

(`subversion` was used once to fetch the source; not needed for building.)

## Build

```sh
./build.sh
```

The build is an Imake build. `xmkmf` regenerates the Makefile from
`source/Imakefile`; the fractional-scale protocol is scanned by
`wayland-scanner` like the other bundled protocols.

`build.sh` deletes every `.o` file and the `12to11` binary before `make`. The
Imake-generated Makefile does not track header dependencies. Without the clean
step, changing a struct in `compositor.h` leaves some objects compiled against
the old layout, which corrupts surface state at runtime: wrong viewport sizes,
jank, transparent strips, and crashes. A full rebuild takes under a minute and
is always safe.

## Run

```sh
./run-brave-wayland.sh
```

* The script starts 12to11 if it is not already running, discovers its
  private `wayland-12to11-N` socket by probing for the unique `test_manager`
  global, and launches Brave against it.
* It uses your normal Brave profile by default. **Close any running X11 Brave
  first**, otherwise Chromium hands the request to that instance and no
  Wayland window appears.
* To run side-by-side with the X11 Brave, use a separate profile:

  ```sh
  BRAVE_PROFILE="$HOME/.config/BraveSoftware/Brave-Wayland" ./run-brave-wayland.sh
  ```

* Pass URLs/arguments straight through:

  ```sh
  ./run-brave-wayland.sh https://example.com
  ```

### Keyring requirement

Brave runs with `--password-store=gnome-libsecret`, so cookies and saved
passwords are encrypted with the key held by gnome-keyring. If the Secret
Service is not reachable on the session bus, Chromium cannot decrypt them, and
it deletes every cookie in each affected site group instead of leaving it
alone. That is a permanent logout from those sites, not a recoverable error.

The launcher therefore looks for `org.freedesktop.secrets` before starting a
browser process and refuses to start one when it is missing:

```
error: no Secret Service on this session bus, refusing to start Brave.
```

The check is skipped when Brave is already running on the same profile, because
that launch only hands the request to the running instance and reads no
cookies. A throwaway profile can bypass it with `BRAVE_SKIP_SECRETS_CHECK=1`.

To repair a session rather than bypassing the check:

```sh
systemctl --user start gnome-keyring-daemon.service
printf '%s\n' "$DBUS_SESSION_BUS_ADDRESS"   # expect unix:path=/run/user/<uid>/bus
```

A private `dbus-daemon` in `DBUS_SESSION_BUS_ADDRESS` (seen once when a session
was started outside the systemd user manager) has no Secret Service on it; that
is exactly the case this check catches.

## Menu entries

Two user-level entries are installed in `~/.local/share/applications/`:

* **`brave-browser.desktop`** — overrides the system Brave entry. It is named
  **"Brave Web Browser"** and every `Exec` line (normal, new window, private
  window) points at `run-brave-wayland.sh`. This is the default launcher.
* **`brave-browser-x11.desktop`** — named **"Brave Web Browser (X11)"** and
  runs `/usr/bin/brave-browser-stable --ozone-platform=x11 %U` directly. It
  has no `MimeType`, so it does not steal link handling from the default
  entry.

Refresh the desktop database after editing them:

```sh
update-desktop-database ~/.local/share/applications 2>/dev/null || true
```

If the XFCE menu still shows the old entry, log out/in or restart the panel.
`brave-wayland-12to11.desktop` in this directory is an optional standalone
entry ("Brave (Wayland via 12to11)"); it is not installed by default.

`xdg-settings get default-web-browser` reports `brave-browser.desktop`, so
links opened through the XDG default also go through the Wayland launcher.

## Verify

Scaling:

```sh
XDG_RUNTIME_DIR=/run/user/$(id -u) WAYLAND_DISPLAY=wayland-12to11-0 \
  wayland-info | grep -iE 'fractional|scale:'
```

Expected:

```
scale: 1,
interface: 'wp_fractional_scale_manager_v1', version: 1, name: 11
```

`wl_output.scale` stays 1 (the integer fallback); the fractional object
supplies 1.1. A 1200x800 logical Brave window should appear as 1320x881 in
`wmctrl -lG`, with `devicePixelRatio` 1.1 in the page.

Replace `0` with the actual suffix if 12to11 picked another socket number
(`wayland-12to11-1`, etc.). The launcher prints the socket it uses.

Gestures:

```sh
XDG_RUNTIME_DIR=/run/user/$(id -u) WAYLAND_DISPLAY=wayland-12to11-0 \
  wayland-info | grep -i gesture
```

Expected:

```
interface: 'zwp_pointer_gestures_v1', version: 3, name: 20
```

## Caveats / known issues

1. **GPU: rasterization on, compositing off.** 12to11's
   `zwp_linux_dmabuf_v1` v4 feedback is incomplete (`device switching in
   dmabuf feedback` is not implemented), and full GPU compositing makes Brave
   abort with:

   ```
   invalid format/modifiers specified for version 4 resource
   ```

   Even with the v3 path the buffers are X-tiled i915 buffers that 12to11's
   XRender/DRI3 path does not display (the window goes blank). The launcher
   therefore uses `--disable-gpu-compositing`: Chromium still rasterizes tiles
   on the GPU, but presents the final frame through `wl_shm`, which 12to11
   handles correctly. This is dramatically more responsive for pinch/pan than
   the old `--disable-gpu` (checked: with this flag the surface uses
   `wl_shm`, zero dmabuf buffers). Set `BRAVE_SOFTWARE=1` for the old
   pure-software path, and `TWELVE_TO_ELEVEN_DMABUF_V3=1` when starting
   12to11 to advertise dmabuf v3 for experiments.
2. **Same-profile handoff.** Chromium routes a new launch to an existing
   process using the same profile. The X11 Brave and the Wayland Brave share
   `~/.config/BraveSoftware/Brave-Browser` by default, so close the X11
   instance before clicking the Wayland entry (or set `BRAVE_PROFILE`).
3. **The 1.1x scale is advertised by 12to11, not read from an XFCE setting.**
   XFCE's `Xft/DPI=106` is only font DPI; 12to11's `Gdk/WindowScalingFactor`
   is 1. The fractional value lives in `source/fractional_scale.c`.
4. **12to11 is unmaintained.** Last commit r193, November 2022. It says it is
   incomplete and was only tested on GNOME Shell.
5. **Frame pacing is static but now uses the window's output.** 12to11 wants
   EWMH frame synchronization (`_NET_WM_FRAME_DRAWN` / `_NET_WM_FRAME_TIMINGS`).
   `xfwm4` only provides `_NET_WM_SYNC_REQUEST`, so 12to11 falls back to a
   static frame timer. It previously used the **slowest** output's refresh
   (60 Hz here, because of the 1920x1200 DP-1), which paced even a 144 Hz
   window at 60 Hz and added input latency. `XLOutputGetRefreshForWindow()`
   now picks the refresh of the output under the window instead (the frame
   clock is created while the X window is still at 0,0, so in practice this
   means the primary output; a window moved to the 60 Hz monitor later keeps
   the faster pacing, which is harmless but wastes some CPU).
6. **Frame extents and the residual 1px.** Chromium sets
   `_GTK_FRAME_EXTENTS` to `0,1,0,1`, which used to make a maximized window
   one pixel wider and taller than the workarea. 12to11 now forces the
   extents to `0,0,0,0` while the toplevel is maximized or fullscreen,
   clamps negative extents to zero, and remembers the last stable CSD
   extents so a stale subcompositor during a transition cannot restore the
   old values. On a 1200-high output a 1px strip can still remain: the
   window is `1920x1200`, but `floor(1200 / 1.1) = 1090` and
   `1090 * 1.1 = 1199.0`, so the client surface is `1920x1199`. This is
   fractional-scale rounding, not the old extents overflow; outputs whose
   scaled height has a fractional part (e.g. `1920x1029` at 1.1x) fill
   exactly.
7. **X11 only.** Do not run this inside the XFCE-Wayland session; 12to11 is
   meant to sit on top of a real X server.
8. **Mouse wheel uses the pixel `axis` path.** Brave ignored
   `wl_pointer.axis_value120` events from devices that never announce an
   `axis_source` (mouse wheels); touchpads worked because 12to11 already used
   pixel `wl_pointer.axis` plus `axis_source(finger)` for them.
   `SendScrollAxis()` in `source/seat.c` now always sends pixel `axis` values
   and declares `axis_source(wheel)` for non-touchpad devices, so mouse-wheel
   scrolling works.
9. **Unmaintained code, so treat it as an experiment.** Keeping the source and
   build here makes it reproducible.
10. **Fullscreen and maximized state.** Entering fullscreen uses the current
    X window size instead of the stale pending configure size, so the client
    surface fills the screen immediately. Leaving fullscreen restores the
    maximized state if the window was maximized before it became fullscreen;
    Xfwm4 sometimes clears the state first, so 12to11 re-sets it with a
    short retry timer (50 ms, up to 20 attempts) and only stops once the WM
    reports `_NET_WM_STATE_MAXIMIZED_HORZ`/`VERT` again.
11. **Monitor hotplug.** Removing an output used to free every client
    `wl_output` resource before the global, so Brave saw `delete_id` first
    and could use or release a freed proxy, which killed it when a monitor
    was unplugged. `FreeOutput()` now sends `wl_global_remove` first and
    keeps the resources alive with their user data cleared until the client
    releases them or disconnects.

## Stopping / restarting

Stop the translator (closing Brave does not stop it):

```sh
pkill -x 12to11
```

Clean rebuild:

```sh
./build.sh
```

`build.sh` always removes the object files before compiling, so no separate
`make clean` is needed.

After changing the fractional scale, rebuild and restart 12to11 so the new
`preferred_scale` is sent; the launcher starts it again on demand.

[12to11]: https://sourceforge.net/p/twelveto11/code/HEAD/tree/
