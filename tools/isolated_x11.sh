#!/usr/bin/env bash
# Run an X11 client on an owned Xvfb with a small ICCCM test WM.
# The caller's display, Wayland session, authentication, and Vulkan overrides are never reused.
set -Eeuo pipefail

readonly SAFE_PATH=/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin
export PATH=$SAFE_PATH
umask 077

SESSION_DIR=
XVFB_RUN_PID=
WORKER_PID_FILE=
WORKER_WM_PID=
WORKER_CLIENT_PID=
WORKER_WM_LOG=

usage() {
  cat <<'USAGE'
Usage:
  tools/isolated_x11.sh -- /absolute/path/to/program [arguments...]

Runs the program on a private xvfb-run -a display with a minimal ICCCM test WM.
The launcher performs a real XIconifyWindow/unmap/WM_STATE/map probe before the client.
USAGE
}

fail() { printf 'isolated_x11: %s\n' "$*" >&2; exit 1; }

stop_owned_worker_children() {
  local pid
  for pid in "${WORKER_CLIENT_PID:-}" "${WORKER_WM_PID:-}"; do
    [[ -n $pid ]] || continue
    if kill -0 "$pid" 2>/dev/null; then
      kill -TERM "$pid" 2>/dev/null || true
      wait "$pid" 2>/dev/null || true
    fi
  done
  WORKER_CLIENT_PID=
  WORKER_WM_PID=
}

worker_cleanup() {
  local status=$?
  trap - EXIT INT TERM HUP
  stop_owned_worker_children
  if (( status != 0 )) && [[ -n ${WORKER_WM_LOG:-} && -s $WORKER_WM_LOG ]]; then
    printf '\n--- private test WM log ---\n' >&2
    cat -- "$WORKER_WM_LOG" >&2
  fi
  [[ -n ${WORKER_PID_FILE:-} ]] && rm -f -- "$WORKER_PID_FILE"
  exit "$status"
}

worker_signal() {
  local status=$1
  exit "$status"
}

worker_main() {
  shift
  (( $# >= 8 )) || fail 'internal worker arguments are incomplete'
  local wm=$1
  local probe=$2
  local client=$3
  local icd=$4
  local private_home=$5
  local private_tmp=$6
  local session=$7
  WORKER_PID_FILE=$8
  shift 8
  WORKER_WM_PID=
  WORKER_CLIENT_PID=
  WORKER_WM_LOG=$session/wm.log
  printf '%s\n' "$$" >"$WORKER_PID_FILE"
  trap worker_cleanup EXIT
  trap 'worker_signal 130' INT
  trap 'worker_signal 143' TERM
  trap 'worker_signal 129' HUP

  local -a client_args=("$client" "$@")
  local display_name=${DISPLAY-}
  local authority=${XAUTHORITY-}
  local user_name
  user_name=$(id -un)

  [[ $display_name =~ ^:[0-9]+(\.[0-9]+)?$ ]] || fail "xvfb-run did not generate a private local DISPLAY: ${display_name:-<unset>}"
  [[ -n $authority && -f $authority ]] || fail 'xvfb-run did not supply its private Xauthority file'

  # The WM needs only the private display credentials, never the caller's session or Vulkan setup.
  env -i \
    "PATH=$SAFE_PATH" "HOME=$private_home" "USER=$user_name" "LOGNAME=$user_name" \
    'LANG=C.UTF-8' "DISPLAY=$display_name" "XAUTHORITY=$authority" \
    "$wm" --wm >"$WORKER_WM_LOG" 2>&1 &
  WORKER_WM_PID=$!

  # This probe waits for the WM marker, verifies environment isolation, then checks server-side
  # mapping and ICCCM WM_STATE changes through real Xlib requests.
  env -i \
    "PATH=$SAFE_PATH" "HOME=$private_home" "USER=$user_name" "LOGNAME=$user_name" \
    'LANG=C.UTF-8' "TMPDIR=$private_tmp" \
    "XDG_CONFIG_HOME=$private_home/.config" "XDG_CACHE_HOME=$private_home/.cache" \
    "XDG_DATA_HOME=$private_home/.local/share" "XDG_STATE_HOME=$private_home/.local/state" \
    "DISPLAY=$display_name" "XAUTHORITY=$authority" \
    "WYRM_TEST_GLFW_X11=1" "VK_DRIVER_FILES=$icd" \
    "$probe" --probe "$icd" "$private_home" "$private_tmp"

  printf 'isolated_x11: verified private Xvfb display %s, ICCCM WM, and isolated X11 environment\n' "$display_name" >&2

  set +e
  env -i \
    "PATH=$SAFE_PATH" "HOME=$private_home" "USER=$user_name" "LOGNAME=$user_name" \
    'LANG=C.UTF-8' 'LC_ALL=C.UTF-8' "TMPDIR=$private_tmp" \
    "XDG_CONFIG_HOME=$private_home/.config" "XDG_CACHE_HOME=$private_home/.cache" \
    "XDG_DATA_HOME=$private_home/.local/share" "XDG_STATE_HOME=$private_home/.local/state" \
    "DISPLAY=$display_name" "XAUTHORITY=$authority" \
    "WYRM_TEST_GLFW_X11=1" "VK_DRIVER_FILES=$icd" \
    "${client_args[@]}" &
  WORKER_CLIENT_PID=$!
  wait "$WORKER_CLIENT_PID"
  local client_status=$?
  WORKER_CLIENT_PID=
  set -e
  return "$client_status"
}

outer_cleanup() {
  local status=$?
  trap - EXIT INT TERM HUP
  if [[ -n ${XVFB_RUN_PID:-} ]] && kill -0 "$XVFB_RUN_PID" 2>/dev/null; then
    local worker_pid=
    if [[ -n ${WORKER_PID_FILE:-} && -r $WORKER_PID_FILE ]]; then
      read -r worker_pid <"$WORKER_PID_FILE" || true
    fi
    if [[ $worker_pid =~ ^[0-9]+$ ]]; then
      # The worker trap stops its owned client and WM before xvfb-run tears down Xvfb.
      kill -TERM "$worker_pid" 2>/dev/null || true
    else
      # No worker could have started any owned client processes yet.
      kill -TERM "$XVFB_RUN_PID" 2>/dev/null || true
    fi
    wait "$XVFB_RUN_PID" 2>/dev/null || true
  fi
  [[ -n ${SESSION_DIR:-} ]] && rm -rf -- "$SESSION_DIR"
  exit "$status"
}

outer_signal() {
  local status=$1
  exit "$status"
}

outer_main() {
  [[ ${1-} == -- ]] || { usage >&2; fail "expected '--' before the client command"; }
  shift
  (( $# > 0 )) || { usage >&2; fail 'missing client command'; }
  local client=$1
  shift
  [[ $client == /* ]] || fail "client executable must be an absolute path: $client"
  [[ -x $client && ! -d $client ]] || fail "client is not executable: $client"

  local xvfb_run xauth cc
  xvfb_run=$(command -v xvfb-run) || fail 'required program not found: xvfb-run'
  xauth=$(command -v xauth) || fail 'required program not found: xauth'
  cc=$(command -v cc) || fail 'required program not found: cc'
  [[ -x $xauth ]] || fail 'xauth is not executable'
  [[ -x $cc ]] || fail 'cc is not executable'

  readonly LAVAPIPE_ICD=/usr/share/vulkan/icd.d/lvp_icd.x86_64.json
  [[ -r $LAVAPIPE_ICD ]] || fail "lavapipe ICD manifest not found: $LAVAPIPE_ICD"

  local script_dir root session private_home private_tmp wm_binary probe_binary user_name xvfb_args status
  script_dir=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd -P)
  root=$(cd -- "$script_dir/.." && pwd -P)
  mkdir -p -- "$root/build/X11"
  SESSION_DIR=$(mktemp -d "$root/build/X11/session.XXXXXXXX")
  session=$SESSION_DIR
  chmod 700 "$session"
  private_home=$session/home
  private_tmp=$session/tmp
  mkdir -p "$private_home/.config" "$private_home/.cache" \
    "$private_home/.local/share" "$private_home/.local/state" "$private_tmp"
  chmod 700 "$private_home" "$private_tmp"

  wm_binary=$session/x11_icccm_test
  probe_binary=$wm_binary
  "$cc" -std=c11 -O2 -Wall -Wextra -Wpedantic -Werror \
    "$script_dir/../tests/desktop/x11_icccm_test.c" -lX11 -o "$wm_binary" || {
      rm -rf -- "$session"
      SESSION_DIR=
      fail 'could not build the private Xlib ICCCM test WM/probe'
    }

  user_name=$(id -un)
  xvfb_args='-screen 0 1280x800x24 -nolisten tcp -noreset'
  WORKER_PID_FILE=$session/worker.pid
  trap outer_cleanup EXIT
  trap 'outer_signal 130' INT
  trap 'outer_signal 143' TERM
  trap 'outer_signal 129' HUP

  # env -i prevents any display, Xauthority, Wayland, desktop, or loader state from leaking in.
  # xvfb-run -a is mandatory: failure is fatal and never falls back to an existing display.
  env -i \
    "PATH=$SAFE_PATH" "HOME=$private_home" "USER=$user_name" "LOGNAME=$user_name" \
    'LANG=C.UTF-8' "TMPDIR=$private_tmp" \
    "VK_DRIVER_FILES=$LAVAPIPE_ICD" 'WYRM_TEST_GLFW_X11=1' \
    "$xvfb_run" -a -s "$xvfb_args" \
    "$script_dir/isolated_x11.sh" --_worker \
    "$wm_binary" "$probe_binary" "$client" "$LAVAPIPE_ICD" \
    "$private_home" "$private_tmp" "$session" "$WORKER_PID_FILE" "$@" &
  XVFB_RUN_PID=$!
  set +e
  wait "$XVFB_RUN_PID"
  status=$?
  XVFB_RUN_PID=
  set -e
  return "$status"
}

if [[ ${1-} == --_worker ]]; then
  worker_main "$@"
else
  outer_main "$@"
fi
