#!/usr/bin/env bash
#
# Launch Brave on the Wayland ozone backend, picking the right path for the
# session it is started from:
#
#   X11 session (XFCE, ...)      -> 12to11 (Wayland-on-X11), then Brave on Wayland
#   Wayland session (labwc, ...) -> the compositor directly, 12to11 is skipped
#
# In an X11 session the pinch-to-zoom path is:
#   libinput -> xf86-input-libinput -> Xorg XInput 2.4 gestures
#            -> 12to11 (zwp_pointer_gestures_v1)
#            -> Brave --ozone-platform=wayland
# A native Wayland session already delivers gestures to the client, so there is
# nothing for 12to11 to translate there.
#
# Usage:
#   ./run-brave-wayland.sh [brave arguments...]
#
# Environment:
#   BRAVE_PROFILE   profile directory (default: your normal Brave profile)
#   BRAVE_BIN       Brave executable (default: /usr/bin/brave-browser-stable)
#   BRAVE_EXTRA     extra flags appended to the Brave command line
#   TWELVE_TO_ELEVEN_DEBUG_FULLSCREEN=1
#                   log fullscreen/maximize geometry transitions to 12to11.log
#
# X11/12to11 only: the 1.1x display scale is advertised by 12to11 through
# wp_fractional_scale_v1. Do not pass --force-device-scale-factor there;
# Chromium would apply it a second time and render at 1.21x. In a native
# Wayland session the compositor owns the scale.
#
# --password-store=gnome-libsecret pins the cookie/password encryption key to
# the gnome-keyring secret. Without it Chromium picks the store from
# XDG_CURRENT_DESKTOP and falls back to the hardcoded "basic" key in any
# session it does not recognise (e.g. labwc). Cookies written with the keyring
# key then fail to decrypt, and Chromium deletes the entire eTLD group for each
# such cookie, which logs you out of every site. Never let it choose.
#
# For the same reason the launcher refuses to start a browser process when the
# Secret Service is not reachable on the session bus: a browser that starts
# without the key deletes the cookies it cannot decrypt. The check is skipped
# when Brave is already running on this profile, because that launch only hands
# the request to the running instance and reads no cookies itself.
#
# Rendering (X11/12to11 only): --disable-gpu-compositing keeps GPU
# rasterization (fast tiles and pinch/pan) but makes the browser present frames
# through wl_shm, which 12to11 can display. Full GPU compositing would use
# dmabuf, which 12to11 cannot import yet (tiled buffers show up blank). A native
# Wayland compositor imports dmabuf fine, so that path keeps the normal GPU
# pipeline. Set BRAVE_SOFTWARE=1 for the old, much laggier --disable-gpu
# software path in either session.

set -u

HERE="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
TRANSLATOR="$HERE/source/12to11"
LOG="$HERE/12to11.log"
BRAVE="${BRAVE_BIN:-/usr/bin/brave-browser-stable}"
PROFILE="${BRAVE_PROFILE:-$HOME/.config/BraveSoftware/Brave-Browser}"
RUNTIME="${XDG_RUNTIME_DIR:-/run/user/$(id -u)}"

die() { printf 'error: %s\n' "$*" >&2; exit 1; }

[ -x "$BRAVE" ] || die "Brave not found at $BRAVE."

# Which display server are we running under? XDG_SESSION_TYPE is authoritative
# when the session manager sets it; fall back to the display variables when it
# is missing or says something like "tty".
SESSION_TYPE="${XDG_SESSION_TYPE:-}"
case "$SESSION_TYPE" in
  wayland|x11) ;;
  *)
    if [ -n "${WAYLAND_DISPLAY:-}" ]; then
      SESSION_TYPE=wayland
    elif [ -n "${DISPLAY:-}" ]; then
      SESSION_TYPE=x11
    else
      die "cannot detect the session type (XDG_SESSION_TYPE, WAYLAND_DISPLAY and DISPLAY are all unset)."
    fi
    ;;
esac

export XDG_RUNTIME_DIR="$RUNTIME"

# If the default profile is already owned by a running Brave, Chromium hands the
# request to that instance instead of opening a new window.
if [ "$PROFILE" = "$HOME/.config/BraveSoftware/Brave-Browser" ] \
   && pgrep -x brave >/dev/null 2>&1; then
  printf 'note: a Brave instance is already running. If it uses the same profile,\n' >&2
  printf '      this launch will hand the request to it instead of opening a new\n' >&2
  printf '      window. Close it first, or set BRAVE_PROFILE to a separate directory.\n' >&2
fi

# --- never start a browser that cannot read its own cookies -----------------
# Chromium deletes every cookie it fails to decrypt, per eTLD group. With
# --password-store=gnome-libsecret the key lives in the Secret Service, so a
# launch that cannot reach it destroys saved logins instead of failing.

# True when a Brave main process already owns $PROFILE. Such a launch is handed
# to that instance and reads no cookies itself, so the keyring does not matter.
profile_in_use() {
  local p comm
  for p in /proc/[0-9]*; do
    { read -r comm < "$p/comm"; } 2>/dev/null || continue
    case "$comm" in brave*) ;; *) continue ;; esac
    grep -qzF -- "--user-data-dir=$PROFILE" "$p/cmdline" 2>/dev/null || continue
    grep -qz -- '--type=' "$p/cmdline" 2>/dev/null && continue
    return 0
  done
  return 1
}

# The Secret Service is socket-activated, so give it a moment to appear before
# concluding that it is missing.
secret_service_present() {
  local i out
  for i in $(seq 1 20); do
    if command -v gdbus >/dev/null 2>&1; then
      out="$(gdbus call --session --dest org.freedesktop.DBus \
        --object-path /org/freedesktop/DBus \
        --method org.freedesktop.DBus.GetNameOwner \
        org.freedesktop.secrets 2>/dev/null)"
    else
      out="$(dbus-send --session --print-reply --dest=org.freedesktop.DBus \
        /org/freedesktop/DBus org.freedesktop.DBus.GetNameOwner \
        string:org.freedesktop.secrets 2>/dev/null)"
    fi
    [ -n "$out" ] && return 0
    sleep 0.1
  done
  return 1
}

if [ "${BRAVE_SKIP_SECRETS_CHECK:-0}" != "1" ] \
   && ! profile_in_use \
   && ! secret_service_present; then
  cat >&2 <<'EOF'
error: no Secret Service on this session bus, refusing to start Brave.

  Brave encrypts cookies and passwords with the gnome-keyring key
  (--password-store=gnome-libsecret). A browser that starts without that key
  cannot decrypt them, and it deletes every cookie in each affected site group
  instead of leaving them alone, which logs you out of those sites for good.

  Fix the session rather than forcing the launch:
    systemctl --user start gnome-keyring-daemon.service
    printf '%s\n' "$DBUS_SESSION_BUS_ADDRESS"   # expect unix:path=/run/user/<uid>/bus

  A throwaway profile can skip the check:
    BRAVE_PROFILE=$(mktemp -d) BRAVE_SKIP_SECRETS_CHECK=1 ./run-brave-wayland.sh
EOF
  exit 1
fi

# Native Wayland session: the compositor is already the display server, so
# there is nothing to translate. Talk to it directly and keep the normal GPU
# path (dmabuf works here).
if [ "$SESSION_TYPE" = "wayland" ] && [ -n "${WAYLAND_DISPLAY:-}" ]; then
  GPU_FLAGS=()
  if [ "${BRAVE_SOFTWARE:-0}" = "1" ]; then
    GPU_FLAGS=(--disable-gpu)
  fi

  exec "$BRAVE" \
    --ozone-platform=wayland \
    --password-store=gnome-libsecret \
    ${GPU_FLAGS[@]+"${GPU_FLAGS[@]}"} \
    --user-data-dir="$PROFILE" \
    --no-first-run --no-default-browser-check \
    ${BRAVE_EXTRA:-} \
    "$@"
fi

# X11 session: bring up (or reuse) 12to11 and point Brave at its socket.
[ -n "${DISPLAY:-}" ] || die "DISPLAY is not set; run this inside an X11 session."
[ -x "$TRANSLATOR" ] || die "12to11 is not built; run $HERE/build.sh first."

# Find the socket of an already-running 12to11 by probing for its unique
# "test_manager" global. This avoids assuming wayland-0..N numbering.
find_socket() {
  local s name
  for s in "$RUNTIME"/wayland-*; do
    [ -S "$s" ] || continue
    name="$(basename "$s")"
    # Use a timeout: a wedged 12to11 can leave wayland-info polling forever,
    # which used to hang the launcher (and leave stale probe processes).
    if XDG_RUNTIME_DIR="$RUNTIME" WAYLAND_DISPLAY="$name" \
         timeout 2 wayland-info 2>/dev/null | grep -q 'test_manager'; then
      printf '%s\n' "$name"
      return 0
    fi
  done
  return 1
}

SOCK=""
if pgrep -x 12to11 >/dev/null 2>&1; then
  SOCK="$(find_socket || true)"
fi

if [ -z "$SOCK" ]; then
  : > "$LOG"
  TWELVE_TO_ELEVEN_DEBUG_FULLSCREEN="${TWELVE_TO_ELEVEN_DEBUG_FULLSCREEN:-0}" \
    nohup setsid stdbuf -oL "$TRANSLATOR" -printsocket >>"$LOG" 2>&1 </dev/null &
  for _ in $(seq 1 50); do
    # The log may start with libwayland "unable to lock lockfile" warnings
    # for socket names that are already in use; the socket name itself is
    # the first line that begins with "wayland-".
    SOCK="$(grep -m1 '^wayland-' "$LOG" 2>/dev/null)"
    [ -n "$SOCK" ] && break
    sleep 0.1
  done
fi

[ -n "$SOCK" ] || die "could not start 12to11; see $LOG"

export WAYLAND_DISPLAY="$SOCK"

# GPU rasterization with shared-memory presentation (see header).
GPU_FLAGS=(--disable-gpu-compositing)
if [ "${BRAVE_SOFTWARE:-0}" = "1" ]; then
  GPU_FLAGS=(--disable-gpu)
fi

exec "$BRAVE" \
  --ozone-platform=wayland \
  --password-store=gnome-libsecret \
  "${GPU_FLAGS[@]}" \
  --user-data-dir="$PROFILE" \
  --no-first-run --no-default-browser-check \
  ${BRAVE_EXTRA:-} \
  "$@"
