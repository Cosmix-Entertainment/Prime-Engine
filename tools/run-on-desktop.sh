#!/usr/bin/env bash
# Run Prime-Engine on a different desktop, so it does not interrupt what you
# are doing on the current one.
#
# WHY THIS IS NEEDED AT ALL
# -------------------------
# Under Wayland, a client cannot position or move its own window - the
# compositor decides. So "put the window on desktop 4" is impossible from
# inside the engine on a Wayland session.
#
# The workaround is to run the engine through XWayland (SDL_VIDEODRIVER=x11).
# XWayland windows are ordinary X11 windows, so wmctrl can move them between
# GNOME workspaces. Verified working: window moved from desktop 3 to desktop 4
# and kept rendering (PIXELS 24238).
#
# Rendering is unaffected: same Vulkan device, same pipelines, same pixel counts.
# The only difference is which windowing protocol delivers the surface.
#
# USAGE
#   ./tools/run-on-desktop.sh              # desktop 4 (0-indexed, so the 5th)
#   ./tools/run-on-desktop.sh 1            # desktop 2
#   ./tools/run-on-desktop.sh 4 --Release  # extra args pass through to PBS.py
#
# NOTE: GNOME numbers workspaces from 0 here. `wmctrl -d` lists them.

set -uo pipefail

TARGET_DESKTOP="${1:-3}"
if [[ "${TARGET_DESKTOP}" =~ ^[0-9]+$ ]]; then
    shift
else
    # First arg was not a number, so it is a PBS flag - use the default desktop.
    TARGET_DESKTOP=3
fi

REPO_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "${REPO_ROOT}" || exit 1

WINDOW_TITLE="sup brotha"

if ! command -v wmctrl >/dev/null; then
    echo "wmctrl is required to move the window between desktops." >&2
    echo "Install it, or just run the engine normally." >&2
    exit 1
fi

# Build first, so the build log is visible on the CURRENT desktop and a build
# failure does not leave a half-moved window.
echo "=== Building ==="
if ! python3 PBS/PBS.py "$@"; then
    echo "Build failed - not launching." >&2
    exit 1
fi

# Record where we are, so we can put the window back afterwards.
ORIGIN_DESKTOP="$(wmctrl -d | awk '$2 == "*" {print $1}')"
echo "=== Current desktop: ${ORIGIN_DESKTOP}, target: ${TARGET_DESKTOP} ==="

# Launch under XWayland, fully detached.
#
# WHY THE REDIRECT AND setsid MATTER: a backgrounded child inherits the parent's
# stdout, so whatever launched this script keeps its pipe open and waits for the
# engine to exit - i.e. forever. Redirecting to a log file closes that pipe, and
# setsid detaches the process group so closing the terminal does not kill the
# engine either. Both were needed; without them the script appears to hang.
ENGINE_LOG="${REPO_ROOT}/logs/desktop-run.log"
mkdir -p "${REPO_ROOT}/logs"
SDL_VIDEODRIVER=x11 setsid ./bin/PrimeEngine > "${ENGINE_LOG}" 2>&1 < /dev/null &
ENGINE_PID=$!
disown 2>/dev/null || true

# Wait for the window to appear. Poll rather than sleep a fixed time, because
# build/startup time varies and a fixed sleep is how flaky scripts happen.
WINDOW_ID=""
for _ in $(seq 1 50); do
    WINDOW_ID="$(wmctrl -l | awk -v t="${WINDOW_TITLE}" 'index($0, t) {print $1; exit}')"
    [[ -n "${WINDOW_ID}" ]] && break
    # If the engine died, stop waiting - it will never produce a window.
    kill -0 "${ENGINE_PID}" 2>/dev/null || break
    sleep 0.2
done

if [[ -z "${WINDOW_ID}" ]]; then
    echo "Engine window never appeared. Leaving it alone." >&2
    exit 1
fi

echo "=== Window ${WINDOW_ID} found, moving to desktop ${TARGET_DESKTOP} ==="
wmctrl -i -r "${WINDOW_ID}" -t "${TARGET_DESKTOP}"

# Verify the move actually happened, rather than trusting the exit code.
sleep 0.3
NOW_DESKTOP="$(wmctrl -l | awk -v id="${WINDOW_ID}" '$1 == id {print $2}')"
if [[ "${NOW_DESKTOP}" == "${TARGET_DESKTOP}" ]]; then
    echo "=== Moved. The engine is now on desktop ${TARGET_DESKTOP}. ==="
else
    echo "=== Move reported but window is on desktop ${NOW_DESKTOP}. ===" >&2
fi

# Leave the engine running in the background and exit. `wait` would block this
# terminal, which defeats the point of "do not interrupt me".
# Stop it with an EXACT name match. `pkill -f PrimeEngine` matches the pattern
# against every command line INCLUDING the shell running it, so it can kill the
# very terminal you typed it in. `-x` matches the process NAME only.
echo "=== Engine PID ${ENGINE_PID}. Stop it with: pkill -x PrimeEngine ==="
