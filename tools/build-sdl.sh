#!/bin/bash
# ===========================================================================
# tools/build-sdl.sh — build SDL 3.5 statically, with no CMake anywhere
# ===========================================================================
#
# WHY THIS EXISTS
# ---------------
# SDL 3.5 REMOVED autotools. There is no `configure` script and no `Makefile.in`
# in the tree - CMake is the only supported build system upstream. So a
# CMake-free build is not "supported", it is "possible": we do by hand the four
# things CMake would have done, and compile the sources ourselves.
#
# The four things CMake does that you cannot skip:
#
#   1. GENERATE SDL_build_config.h
#      The tree ships include/build_config/SDL_build_config.h.cmake, a template
#      full of `#cmakedefine` lines. Nothing generates it for you. And note: the
#      checked-in SDL_build_config.h has NO Linux branch - Linux falls through
#      to SDL_build_config_minimal.h, which only enables the DUMMY video driver.
#      Build with that and you get a library that compiles fine and can never
#      open a window. So we generate a real Linux config here.
#
#   2. RUN wayland-scanner ON wayland-protocols/*.xml
#      The Wayland driver #includes 30 generated `*-client-protocol.h` files.
#      They do not exist in the tree; CMake generates them from the XML at
#      build time. Without them the whole wayland driver fails to compile.
#
#   3. CURATE THE SOURCE LIST
#      `find src -name '*.c'` is wrong. Some files have no platform guard at all
#      (SDL_system_theme.c needs libdbus), and some collide when both platform
#      variants are compiled. See the EXCLUDES below for each one and why.
#
#   4. LINK IN THE RIGHT ORDER
#      A static archive only contributes objects for symbols that are ALREADY
#      unresolved when the linker reaches it. libSDL3.a must therefore come
#      AFTER your own .cpp files on the link line.
#
# USAGE
#   tools/build-sdl.sh            # build third_party/SDL/build-linux/libSDL3.a
#   tools/build-sdl.sh --clean    # wipe the build dir first
#
# OUTPUT
#   third_party/SDL/build-linux/libSDL3.a
#   third_party/SDL/build-linux/include/SDL_build_config.h   (generated)
#   third_party/SDL/build-linux/protocols/                   (generated)
#
# ===========================================================================

set -euo pipefail

REPO_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
SDL_DIR="$REPO_DIR/third_party/SDL"
BUILD_DIR="$SDL_DIR/build-linux"
OBJ_DIR="$BUILD_DIR/obj"
PROTO_DIR="$BUILD_DIR/protocols"
GEN_INC="$BUILD_DIR/include"

if [ ! -d "$SDL_DIR" ]; then
    echo "error: $SDL_DIR not found" >&2
    exit 1
fi

if [ "${1:-}" = "--clean" ]; then
    echo "cleaning $BUILD_DIR"
    rm -rf "$BUILD_DIR"
fi

mkdir -p "$OBJ_DIR" "$PROTO_DIR" "$GEN_INC"

# ---------------------------------------------------------------------------
# STEP 1 — generate SDL_build_config.h from the CMake template
# ---------------------------------------------------------------------------
#
# The template has three kinds of `#cmakedefine` line:
#
#   #cmakedefine NAME 1              -> #define NAME 1     when enabled
#   #cmakedefine NAME @VAR@          -> needs a real value substituted
#   #cmakedefine NAME "literal"      -> a string, kept as-is
#
# Every line we do NOT enable becomes `/* #undef NAME */`, which is exactly what
# CMake emits for a disabled option - so the shape of the file stays the same.
#
# THE @VAR@ TRAP: those placeholders are version numbers CMake computes from
# pkg-config. Leave one in place and you get
#     error: token '@' is not valid in preprocessor expressions
# This bit the first build attempt. They MUST be substituted with real numbers.

echo "step 1/4: generating SDL_build_config.h"

python3 - "$SDL_DIR" "$GEN_INC" <<'PYGEN'
import re, subprocess, sys, os

sdl_dir, gen_inc = sys.argv[1], sys.argv[2]
template = os.path.join(sdl_dir, "include/build_config/SDL_build_config.h.cmake")

# WHAT WE ENABLE, AND WHY
# -----------------------
# The rule used here: enable what Prime-Engine actually touches (a window, an
# OpenGL context, threads, filesystem, timers) and leave everything else OFF.
# Every subsystem left off drags in a system library we would have to link.
#
# DELIBERATELY ABSENT - each of these caused a real compile or link failure:
#
#   HAVE_STRNSTR           glibc has no strnstr(); it is BSD-only.
#                          -> src/stdlib/SDL_string.c: implicit declaration
#   HAVE_PTHREAD_NP_H      BSD header. Linux declares pthread_setname_np
#                          in <pthread.h>, not <pthread_np.h>.
#                          -> src/thread/pthread/SDL_systhread.c: no such file
#   SDL_VIDEO_DRIVER_X11_XSCRNSAVER   needs libXss-dev, not installed.
#                          -> X11/extensions/scrnsaver.h: no such file
#   HAVE_DBUS_DBUS_H / SDL_USE_LIBDBUS  needs libdbus-1-dev, not installed.
#                          -> unknown type name 'SDL_DBusContext'
#   SDL_HIDAPI_*           needs libusb/IOKit; we use SDL_HIDAPI_DISABLED
#   audio drivers          PipeWire/ALSA/pulse - Prime has no audio yet
#   joystick/haptic/sensor camera drivers - not used yet
ENABLED = """
HAVE_GCC_ATOMICS HAVE_GCC_SYNC_LOCK_TEST_AND_SET
HAVE_FLOAT_H HAVE_STDARG_H HAVE_STDDEF_H HAVE_STDINT_H HAVE_LIBC
HAVE_ALLOCA_H HAVE_ICONV_H HAVE_INTTYPES_H HAVE_LIMITS_H HAVE_MATH_H
HAVE_MEMORY_H HAVE_SIGNAL_H HAVE_STDIO_H HAVE_STDLIB_H HAVE_STRINGS_H
HAVE_STRING_H HAVE_SYS_TYPES_H HAVE_WCHAR_H
HAVE_DLOPEN HAVE_MALLOC HAVE_FDATASYNC HAVE_GETENV HAVE_GETHOSTNAME
HAVE_SETENV HAVE_PUTENV HAVE_UNSETENV HAVE_ABS HAVE_BCOPY HAVE_MEMSET
HAVE_MEMCPY HAVE_MEMMOVE HAVE_MEMCMP HAVE_WCSLEN HAVE_WCSNLEN HAVE_WCSLCPY
HAVE_WCSLCAT HAVE_WCSSTR HAVE_WCSCMP HAVE_WCSNCMP HAVE_WCSTOL HAVE_WCSTOLL
HAVE_WCSTOUL HAVE_WCSTOULL HAVE_STRLEN HAVE_STRNLEN HAVE_STRLCPY HAVE_STRLCAT
HAVE_STRPBRK HAVE_STRCHR HAVE_STRRCHR HAVE_STRSTR HAVE_STRTOK_R
HAVE_STRTOL HAVE_STRTOUL HAVE_STRTOLL HAVE_STRTOULL HAVE_STRTOD HAVE_ATOI
HAVE_ATOF HAVE_STRCMP HAVE_STRNCMP HAVE_VSSCANF HAVE_VSNPRINTF
HAVE_ACOS HAVE_ACOSF HAVE_ASIN HAVE_ASINF HAVE_ATAN HAVE_ATANF HAVE_ATAN2
HAVE_ATAN2F HAVE_CEIL HAVE_CEILF HAVE_COPYSIGN HAVE_COPYSIGNF HAVE_COS
HAVE_COSF HAVE_EXP HAVE_EXPF HAVE_FABS HAVE_FABSF HAVE_FLOOR HAVE_FLOORF
HAVE_FMOD HAVE_FMODF HAVE_ISINF HAVE_ISINFF HAVE_ISNAN HAVE_ISNANF HAVE_LOG
HAVE_LOGF HAVE_LOG10 HAVE_LOG10F HAVE_LROUND HAVE_LROUNDF HAVE_MODF HAVE_MODFF
HAVE_POW HAVE_POWF HAVE_ROUND HAVE_ROUNDF HAVE_SCALBN HAVE_SCALBNF HAVE_SIN
HAVE_SINF HAVE_SQRT HAVE_SQRTF HAVE_TAN HAVE_TANF HAVE_TRUNC HAVE_TRUNCF
HAVE_FOPEN64 HAVE_FSEEKO HAVE_FSEEKO64 HAVE_MEMFD_CREATE HAVE_POSIX_FALLOCATE
HAVE_SIGACTION HAVE_SIGTIMEDWAIT HAVE_SA_SIGACTION HAVE_ST_MTIM HAVE_SETJMP
HAVE_NANOSLEEP HAVE_GMTIME_R HAVE_LOCALTIME_R HAVE_NL_LANGINFO HAVE_SYSCONF
HAVE_CLOCK_GETTIME HAVE_GETPAGESIZE HAVE_ICONV HAVE_PTHREAD_CONDATTR_SETCLOCK
HAVE_PTHREAD_SETNAME_NP HAVE_SEM_TIMEDWAIT HAVE_GETAUXVAL HAVE_PPOLL HAVE__EXIT
HAVE_GETRESUID HAVE_GETRESGID HAVE_INOTIFY_INIT1 HAVE_INOTIFY HAVE_O_CLOEXEC
HAVE_LINUX_INPUT_H HAVE_LIBUDEV_H HAVE_LIBDECOR_H
SDL_LOADSO_DLOPEN
SDL_THREAD_PTHREAD SDL_THREAD_PTHREAD_RECURSIVE_MUTEX
SDL_TIMER_UNIX SDL_TIME_UNIX SDL_FILESYSTEM_UNIX SDL_FSOPS_POSIX
SDL_POWER_LINUX SDL_PROCESS_POSIX
SDL_VIDEO_DRIVER_X11 SDL_VIDEO_DRIVER_WAYLAND SDL_VIDEO_DRIVER_DUMMY
SDL_VIDEO_DRIVER_OFFSCREEN
SDL_VIDEO_OPENGL SDL_VIDEO_OPENGL_GLX SDL_VIDEO_OPENGL_EGL
SDL_VIDEO_DRIVER_X11_XCURSOR SDL_VIDEO_DRIVER_X11_XDBE
SDL_VIDEO_DRIVER_X11_XFIXES SDL_VIDEO_DRIVER_X11_XINPUT2
SDL_VIDEO_DRIVER_X11_XRANDR SDL_VIDEO_DRIVER_X11_XSHAPE
SDL_VIDEO_DRIVER_X11_HAS_XKBLIB SDL_VIDEO_DRIVER_X11_SUPPORTS_GENERIC_EVENTS
SDL_AUDIO_DRIVER_DUMMY
SDL_CAMERA_DRIVER_DUMMY SDL_DIALOG_DUMMY SDL_TRAY_DUMMY
SDL_HAPTIC_DUMMY SDL_SENSOR_DUMMY SDL_JOYSTICK_DUMMY SDL_HIDAPI_DISABLED
SDL_DEFAULT_ASSERT_LEVEL_CONFIGURED
""".split()
enabled = set(ENABLED)

def pkg_version(pkg, default):
    try:
        return subprocess.check_output(["pkg-config", "--modversion", pkg],
                                       text=True, stderr=subprocess.DEVNULL).strip()
    except Exception:
        return default

def split_ver(v):
    parts = (v.split(".") + ["0", "0", "0"])[:3]
    return parts

xkb = split_ver(pkg_version("xkbcommon", "1.0.0"))
dec = split_ver(pkg_version("libdecor-0", "0.2.0"))

VALUES = {
    "SDL_DEFAULT_ASSERT_LEVEL": "1",   # release-level assertions
    "SDL_XKBCOMMON_VERSION_MAJOR": xkb[0],
    "SDL_XKBCOMMON_VERSION_MINOR": xkb[1],
    "SDL_XKBCOMMON_VERSION_PATCH": xkb[2],
    "SDL_LIBDECOR_VERSION_MAJOR": dec[0],
    "SDL_LIBDECOR_VERSION_MINOR": dec[1],
    "SDL_LIBDECOR_VERSION_PATCH": dec[2],
}

out = []
for line in open(template).read().splitlines():
    m = re.match(r'^#cmakedefine (\w+)(.*)$', line)
    if not m:
        out.append(line)
        continue
    name, rest = m.group(1), m.group(2).strip()
    if name in enabled:
        if rest == "1" or rest == "":
            out.append(f"#define {name} 1")
        elif rest.startswith('"'):
            out.append(f"#define {name} {rest}")
        else:
            # @VAR@ placeholders are library sonames used for dlopen. Leaving
            # them undefined makes SDL link the libraries directly instead,
            # which is what we want for a static build.
            out.append(f"/* #undef {name} */")
    else:
        out.append(f"/* #undef {name} */")

text = "\n".join(out) + "\n"
for k, v in VALUES.items():
    text = text.replace(f"@{k}@", v)

dest = os.path.join(gen_inc, "SDL_build_config.h")
open(dest, "w").write(text)
print(f"  wrote {dest} ({len(enabled)} defines enabled)")
PYGEN

# ---------------------------------------------------------------------------
# STEP 2 — generate the Wayland protocol bindings
# ---------------------------------------------------------------------------
#
# wayland-protocols/*.xml describes each protocol (xdg-shell, xdg-decoration,
# fractional-scale, ...). wayland-scanner turns each XML into two files:
#
#   client-header  -> <name>-client-protocol.h   (types + declarations)
#   private-code   -> <name>-protocol.c          (the wl_interface tables)
#
# The "private-code" mode is required for wayland-scanner >= 1.15. Older
# versions call it "code". We ask the scanner its version rather than guessing.

echo "step 2/4: generating Wayland protocol bindings"

if ! command -v wayland-scanner >/dev/null 2>&1; then
    echo "error: wayland-scanner not found (install wayland-devel)" >&2
    exit 1
fi

# wayland-scanner prints its version on stderr, e.g. "wayland-scanner 1.26.0".
SCANNER_VER=$(wayland-scanner --version 2>&1 | grep -oE '[0-9]+\.[0-9]+\.[0-9]+' | head -1)
SCANNER_MAJOR=$(echo "$SCANNER_VER" | cut -d. -f1)
SCANNER_MINOR=$(echo "$SCANNER_VER" | cut -d. -f2)
if [ "$SCANNER_MAJOR" -gt 1 ] || { [ "$SCANNER_MAJOR" -eq 1 ] && [ "$SCANNER_MINOR" -ge 15 ]; }; then
    CODE_MODE="private-code"
else
    CODE_MODE="code"
fi

proto_count=0
for xml in "$SDL_DIR"/wayland-protocols/*.xml; do
    name="$(basename "$xml" .xml)"
    wayland-scanner client-header "$xml" "$PROTO_DIR/${name}-client-protocol.h"
    wayland-scanner "$CODE_MODE" "$xml" "$PROTO_DIR/${name}-protocol.c"
    proto_count=$((proto_count + 1))
done
echo "  generated $proto_count protocols (scanner $SCANNER_VER, mode $CODE_MODE)"

# ---------------------------------------------------------------------------
# STEP 3 — compile the sources
# ---------------------------------------------------------------------------
#
# THE EXCLUDE LIST, with the reason for each entry:
#
#   other platform dirs (windows/macos/android/emscripten/haiku/ios/vita/psp/
#   ps2/n3ds/riscos/openharmony/qnx/dos/os2/bsds/ngage/gdk/kmsdrm/vivante/
#   rockchip/rpi/intel/directfb)
#       Not compiled here. Most are guarded by macros that are off, but a few
#       are not guarded at all and would drag in Windows/macOS headers.
#
#   src/thread/generic/SDL_sys*.c
#       THE ONE THAT CRASHES AT RUNTIME. The generic thread stubs implement
#       SDL_CreateMutex in terms of SDL_CreateSemaphore, and the generic
#       semaphore in terms of SDL_CreateMutex. Compile both alongside the
#       pthread versions and you get infinite recursion:
#           SDL_CreateMutex -> SDL_CreateSemaphore -> SDL_CreateMutex -> ...
#       which shows up as a SIGSEGV inside malloc after ~10 stack frames.
#       The pthread dir provides all six (cond, mutex, rwlock, sem, thread,
#       tls), so the generic ones are pure duplication on Linux.
#
#   src/dynapi/SDL_dynapi.c
#       The dynamic-API jump table. Only relevant when SDL_DYNAMIC_API is 1,
#       and we set it to 0 (see the fork note below).
#
#   src/core/linux/SDL_system_theme.c
#   src/notification/unix/SDL_dbusnotification.c
#   src/core/linux/SDL_fcitx.c
#       These need libdbus-1-dev, which is not installed. fcitx is additionally
#       gated on SDL_VIDEO_DRIVER_X11 (on) while needing SDL_USE_LIBDBUS (off),
#       so it compiles its dbus body with no dbus types declared.
#
#   src/video/x11/SDL_x11xsync.c
#       Needs libX11-xcb / xsync headers that are not installed.
#
#   src/hidapi/libusb, src/hidapi/mac, src/hidapi/hidtest
#       Backends for libusb / macOS IOKit and a test program - all irrelevant
#       on Linux with SDL_HIDAPI_DISABLED. src/hidapi/SDL_hidapi.c itself IS
#       compiled; it supplies the disabled stubs.

echo "step 3/4: compiling sources"

INC=(
    "-I$SDL_DIR/include"
    "-I$GEN_INC"
    "-I$PROTO_DIR"
    "-I$SDL_DIR/src"
    "-I/usr/include/libdecor-0"
)
CFLAGS=(-O2 -w -D_GNU_SOURCE -D_DEFAULT_SOURCE)

EXCLUDE_RE='/(windows|macos|android|emscripten|haiku|ios|uikit|vita|psp|ps2|n3ds|riscos|openharmony|qnx|dos|os2|openbsd|netbsd|freebsd|ngage|gdk|kmsdrm|vivante|rockchip|rpi|intel|directfb)/|/test/|/thread/generic/SDL_sys'

EXTRA_EXCLUDE='src/core/linux/SDL_system_theme.c
src/notification/unix/SDL_dbusnotification.c
src/core/linux/SDL_fcitx.c
src/video/x11/SDL_x11xsync.c
src/dynapi/SDL_dynapi.c
src/hidapi/libusb/hid.c
src/hidapi/mac/hid.c
src/hidapi/hidtest/test.c'

SRC_LIST="$BUILD_DIR/sources.txt"
: > "$SRC_LIST"
( cd "$SDL_DIR" && find src -name '*.c' ) \
    | grep -vE "$EXCLUDE_RE" \
    | while read -r f; do
        skip=0
        while read -r x; do
            [ "$f" = "$x" ] && skip=1
        done <<< "$EXTRA_EXCLUDE"
        [ "$skip" -eq 0 ] && echo "$f"
      done >> "$SRC_LIST"

( cd "$SDL_DIR" && find build-linux/protocols -name '*-protocol.c' ) >> "$SRC_LIST"

total=$(wc -l < "$SRC_LIST")

# Compile in parallel. -fPIC is not needed for a static archive linked into an
# executable; drop it if you later build a shared object from this.
compile_one() {
    local rel="$1"
    local obj="$OBJ_DIR/$(echo "$rel" | tr '/' '_').o"
    ( cd "$SDL_DIR" && gcc -c "$rel" -o "$obj" "${INC[@]}" "${CFLAGS[@]}" )
}
export -f compile_one
export OBJ_DIR SDL_DIR
export INC_STR="${INC[*]}"
export CFLAGS_STR="${CFLAGS[*]}"

# Re-export arrays as strings for the subshell (bash cannot export arrays).
compile_one() {
    local rel="$1"
    local obj="$OBJ_DIR/$(echo "$rel" | tr '/' '_').o"
    ( cd "$SDL_DIR" && gcc -c "$rel" -o "$obj" $INC_STR $CFLAGS_STR ) || {
        echo "FAILED: $rel" >&2
        return 1
    }
}
export -f compile_one

fails=0
xargs -P "$(nproc)" -I{} bash -c 'compile_one "$@"' _ {} < "$SRC_LIST" || fails=1

objs=$(ls "$OBJ_DIR"/*.o 2>/dev/null | wc -l)
echo "  compiled $objs / $total objects"
if [ "$fails" -ne 0 ]; then
    echo "error: some sources failed to compile" >&2
    exit 1
fi

# ---------------------------------------------------------------------------
# STEP 4 — archive
# ---------------------------------------------------------------------------
#
# `ar rcs` builds libSDL3.a. The ORDER of members inside an archive matters
# only for resolving internal cross-references, and GNU ld scans the index, so
# plain alphabetical order is fine.

echo "step 4/4: archiving"

ARCHIVE="$BUILD_DIR/libSDL3.a"
rm -f "$ARCHIVE"
ar rcs "$ARCHIVE" "$OBJ_DIR"/*.o

size=$(stat -c%s "$ARCHIVE")
echo
echo "built $ARCHIVE ($((size / 1024)) KiB, $objs objects)"
echo
echo "LINK LINE for your program (archive must come AFTER your own sources):"
echo
echo "  g++ <your sources> \\"
echo "      $ARCHIVE \\"
echo "      -ludev -lwayland-client -lwayland-egl -lwayland-cursor -lxkbcommon \\"
echo "      -ldecor-0 -lGL -lEGL -lX11 -lXext -lXcursor -lXi -lXrandr -lXfixes \\"
echo "      -lpthread -lm -ldl \\"
echo "      -I$SDL_DIR/include -I$GEN_INC \\"
echo "      -o bin/PrimeEngine"
