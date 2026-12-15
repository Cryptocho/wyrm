#!/usr/bin/env bash
# Run a native Wayland client in a private wlroots headless session.
# No desktop session, display, input device, audio server, or user bus is inherited.
set -Eeuo pipefail

usage() {
  cat <<'USAGE'
Usage:
  tools/isolated_wayland.sh -- /absolute/path/to/program [arguments...]

Environment:
  WYRM_WAYLAND_DRIVER       radv (default) or lvp
  WYRM_WAYLAND_OUTPUT_SIZE  virtual output size, at least 2560x1440 (default 3200x1800)
  WYRM_WAYLAND_RENDER_NODE  RADV render node only (default /dev/dri/renderD128)
  WYRM_WAYLAND_LOG          optional path for Wayfire and wayland-info diagnostics
USAGE
}

fail() { printf 'isolated_wayland: %s\n' "$*" >&2; exit 1; }

[[ ${1-} == -- ]] || { usage >&2; fail "expected '--' before the client command"; }
shift
(( $# > 0 )) || { usage >&2; fail "missing client command"; }
client=$1
[[ $client == /* ]] || fail "client executable must be an absolute path: $client"
[[ -x $client && ! -d $client ]] || fail "client is not executable: $client"

for required in wayfire wayland-info; do
  command -v "$required" >/dev/null 2>&1 || fail "required program not found: $required"
done

# Pin system utilities and keep the client independent of whichever PATH or HOME
# the interactive desktop happens to provide.
readonly SAFE_PATH=/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin
readonly DRIVER=${WYRM_WAYLAND_DRIVER:-radv}
readonly OUTPUT_SIZE=${WYRM_WAYLAND_OUTPUT_SIZE:-3200x1800}
readonly RENDER_NODE=${WYRM_WAYLAND_RENDER_NODE:-/dev/dri/renderD128}
case "$DRIVER" in
  radv) ICD=/usr/share/vulkan/icd.d/radeon_icd.x86_64.json; WLR_RENDERER=gles2 ;;
  lvp)  ICD=/usr/share/vulkan/icd.d/lvp_icd.x86_64.json; WLR_RENDERER=pixman ;;
  *) fail "WYRM_WAYLAND_DRIVER must be 'radv' or 'lvp', got: $DRIVER" ;;
esac
[[ -r $ICD ]] || fail "Vulkan ICD manifest not found: $ICD"

if [[ $OUTPUT_SIZE =~ ^([0-9]+)x([0-9]+)$ ]]; then
  OUTPUT_WIDTH=${BASH_REMATCH[1]}
  OUTPUT_HEIGHT=${BASH_REMATCH[2]}
else
  fail "WYRM_WAYLAND_OUTPUT_SIZE must be WIDTHxHEIGHT, got: $OUTPUT_SIZE"
fi
(( OUTPUT_WIDTH >= 2560 && OUTPUT_HEIGHT >= 1440 )) || \
  fail "headless output must be at least 2560x1440, got: $OUTPUT_SIZE"

if [[ $DRIVER == radv ]]; then
  [[ $RENDER_NODE =~ ^/dev/dri/renderD[0-9]+$ ]] || \
    fail "RADV compositor device must be a render node (for example /dev/dri/renderD128), got: $RENDER_NODE"
  [[ -c $RENDER_NODE && -r $RENDER_NODE && -w $RENDER_NODE ]] || \
    fail "RADV render node is not accessible: $RENDER_NODE"
fi

SCRIPT_DIR=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd -P)
ROOT=$(cd -- "$SCRIPT_DIR/.." && pwd -P)
SCRATCH=$ROOT/build/Wayland
mkdir -p -- "$SCRATCH"
SESSION=$(mktemp -d "$SCRATCH/session.XXXXXXXX")
chmod 700 "$SESSION"
PRIVATE_HOME=$SESSION/home
RUNTIME=$SESSION/runtime
mkdir -p "$PRIVATE_HOME/.config" "$PRIVATE_HOME/.cache" "$PRIVATE_HOME/.local/share" "$RUNTIME"
chmod 700 "$RUNTIME"
CONFIG=$SESSION/wayfire.ini
SERVER_LOG=$SESSION/wayfire.log
INFO_LOG=$SESSION/wayland-info.txt
SERVER_PID=

cat >"$CONFIG" <<EOF
[core]
plugins =
xwayland = false

[autostart]
autostart_wf_shell = false

[output:HEADLESS-1]
mode = ${OUTPUT_WIDTH}x${OUTPUT_HEIGHT}
EOF

copy_diagnostics() {
  local target=${WYRM_WAYLAND_LOG-}
  [[ -n $target ]] || return 0
  mkdir -p -- "$(dirname -- "$target")"
  {
    printf 'driver=%s\noutput=%s\nclient=' "$DRIVER" "$OUTPUT_SIZE"
    printf ' %q' "$@"
    printf '\n\n--- wayland-info ---\n'
    [[ -f $INFO_LOG ]] && cat -- "$INFO_LOG"
    printf '\n--- wayfire ---\n'
    [[ -f $SERVER_LOG ]] && cat -- "$SERVER_LOG"
  } >"$target"
}

cleanup() {
  local status=$?
  trap - EXIT INT TERM HUP
  if [[ -n ${SERVER_PID-} ]] && kill -0 "$SERVER_PID" 2>/dev/null; then
    kill -TERM "$SERVER_PID" 2>/dev/null || true
    # Wayfire exits promptly when its private client disconnects.
    wait "$SERVER_PID" 2>/dev/null || true
  fi
  copy_diagnostics "${CLIENT_ARGS[@]-}" || true
  rm -rf -- "$SESSION"
  exit "$status"
}
trap cleanup EXIT
trap 'exit 130' INT
trap 'exit 143' TERM
trap 'exit 129' HUP

CLIENT_ARGS=("$@")

# env -i prevents accidental use of the user's real compositor, session bus,
# displays, audio endpoints, input settings, and Vulkan loader overrides.
SERVER_ENV=(
  "PATH=$SAFE_PATH"
  "HOME=$PRIVATE_HOME"
  "USER=$(id -un)"
  "LOGNAME=$(id -un)"
  "LANG=C.UTF-8"
  "XDG_CONFIG_HOME=$PRIVATE_HOME/.config"
  "XDG_CACHE_HOME=$PRIVATE_HOME/.cache"
  "XDG_DATA_HOME=$PRIVATE_HOME/.local/share"
  "XDG_RUNTIME_DIR=$RUNTIME"
  "XDG_SESSION_TYPE=wayland"
  "XDG_SESSION_DESKTOP=wayfire"
  "WLR_BACKENDS=headless"
  "WLR_HEADLESS_OUTPUTS=1"
  "WLR_LIBINPUT_NO_DEVICES=1"
  "WLR_RENDERER=$WLR_RENDERER"
)
if [[ $DRIVER == radv ]]; then
  SERVER_ENV+=("WLR_RENDER_DRM_DEVICE=$RENDER_NODE")
fi

# Wayfire and its diagnostics run entirely inside this private environment.
env -i "${SERVER_ENV[@]}" wayfire -c "$CONFIG" >"$SERVER_LOG" 2>&1 &
SERVER_PID=$!

# Connect only to our private socket, then fail closed unless Wayland reports
# exactly one virtual HEADLESS-1 output at the configured dimensions.
ready=0
WAYLAND_SOCKET_NAME=
for _ in $(seq 1 100); do
  if ! kill -0 "$SERVER_PID" 2>/dev/null; then
    cat -- "$SERVER_LOG" >&2
    fail "Wayfire exited before creating the private display"
  fi
  WAYLAND_SOCKET_NAME=$(awk '/Using socket name / { print $NF }' "$SERVER_LOG" | tail -n 1)
  if [[ -n $WAYLAND_SOCKET_NAME ]] && env -i "PATH=$SAFE_PATH" "HOME=$PRIVATE_HOME" "XDG_CONFIG_HOME=$PRIVATE_HOME/.config" "XDG_CACHE_HOME=$PRIVATE_HOME/.cache" "XDG_DATA_HOME=$PRIVATE_HOME/.local/share" "XDG_RUNTIME_DIR=$RUNTIME" XDG_SESSION_TYPE=wayland "WAYLAND_DISPLAY=$WAYLAND_SOCKET_NAME" wayland-info >"$INFO_LOG" 2>&1; then
    ready=1
    break
  fi
  sleep 0.1
done
(( ready == 1 )) || { cat -- "$SERVER_LOG" "$INFO_LOG" >&2; fail "private Wayland socket did not become ready"; }

output_count=$(grep -Ec "^[[:space:]]*interface: '?wl_output'?,?" "$INFO_LOG" || true)
(( output_count == 1 )) || {
  cat -- "$INFO_LOG" >&2
  fail "expected exactly one Wayland output, found $output_count"
}
grep -Eq '^[[:space:]]*name: HEADLESS-1[[:space:]]*$' "$INFO_LOG" || {
  cat -- "$INFO_LOG" >&2
  fail "the private Wayland output is not HEADLESS-1"
}
grep -Eq "^[[:space:]]*width: ${OUTPUT_WIDTH} px, height: ${OUTPUT_HEIGHT} px," "$INFO_LOG" || {
  cat -- "$INFO_LOG" >&2
  fail "HEADLESS-1 did not report configured mode ${OUTPUT_SIZE}"
}
seat_capabilities=$(awk '
  /^[[:space:]]*interface:.*wl_seat/ { in_seat=1; seat_seen=1; next }
  /^[[:space:]]*interface:/ && in_seat { in_seat=0 }
  in_seat && /capabilities:/ {
    sub(/.*capabilities:[[:space:]]*/, "")
    print
    caps_seen=1
  }
  END { if (!seat_seen || !caps_seen) exit 1 }
' "$INFO_LOG") || fail "Wayland info did not report the private seat capabilities"
[[ -z $seat_capabilities ]] || fail "private Wayland seat unexpectedly exposes input devices: $seat_capabilities"
printf 'isolated_wayland: verified private HEADLESS-1 %s; no seat input; renderer=%s; driver=%s\n' \
  "$OUTPUT_SIZE" "$WLR_RENDERER" "$DRIVER" >&2

CLIENT_ENV=(
  "PATH=$SAFE_PATH"
  "HOME=$PRIVATE_HOME"
  "USER=$(id -un)"
  "LOGNAME=$(id -un)"
  "LANG=C.UTF-8"
  "XDG_CONFIG_HOME=$PRIVATE_HOME/.config"
  "XDG_CACHE_HOME=$PRIVATE_HOME/.cache"
  "XDG_DATA_HOME=$PRIVATE_HOME/.local/share"
  "XDG_RUNTIME_DIR=$RUNTIME"
  "XDG_SESSION_TYPE=wayland"
  "XDG_SESSION_DESKTOP=wayfire"
  "WAYLAND_DISPLAY=$WAYLAND_SOCKET_NAME"
  "VK_DRIVER_FILES=$ICD"
)
# Preserve the caller's working directory and return the client's exact status.
set +e
env -i "${CLIENT_ENV[@]}" "${CLIENT_ARGS[@]}"
client_status=$?
set -e
exit "$client_status"
