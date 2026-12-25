#!/usr/bin/env bash
# ----------------------------------------------------------------------------
#   SPDX-License-Identifier: GPL-2.0-or-later
#   Copyright (c) 2026 B. C. Services
# ----------------------------------------------------------------------------
#   build.sh - build fbMorden (framebuffer touch prompt)
#
#   Runs in any Linux environment that has the toolchains (WSL included),
#   and builds every board; each target is a board, its define
#   (FBM_BOARD_<name>) choosing that board's steps.  On Windows, build.bat
#   beside this script builds the windows board natively and calls this one
#   for the Linux boards; this script's own windows target is the same board
#   cross-compiled, so a Linux machine alone can build all three:
#
#       bash build.sh            # default: static armhf ARMv7 for a sunxi panel
#       bash build.sh sunxi      # same as default
#       bash build.sh native     # the generic board, built for this host
#                                # (plain fbdev; no panel needed to compile)
#       bash build.sh windows    # the windows test window, cross-compiled
#                                # with mingw-w64 (build/fbmorden-windows.exe)
#
#   The source lists are EXPLICIT: every .c file is named here, so removing
#   one fails the build and adding one is deliberate.
#
#   Static linking (sunxi) is safe because the program does no name
#   resolution, so glibc's NSS static-link hazard never applies.
#   After a successful build the script prints what it made - `file`, and
#   for sunxi the CPU architecture tags and any NEEDED entries - for the
#   reader to check.  It reports those; it does not fail on them.
#
#   The script works from its own folder: it changes into it once, at the
#   start, and names every file relative to it, so it runs the same from
#   wherever it is called and wherever the tree is.
#
#   Exit codes: 0 built (the report above printed), 2 unknown target,
#   3 compiler missing, 4 the script's own folder could not be entered or
#   its build/ folder made, anything else the compiler's own failure code.
# ----------------------------------------------------------------------------

set -u

# ----------------------------------------------------------------------------
#   Work from this script's own folder; every path below is relative to it.
# ----------------------------------------------------------------------------
cd "$(dirname "$0")" || exit 4

SRC_DIR="src"
OUT_DIR="build"

# ----------------------------------------------------------------------------
#   Explicit source lists - one line per translation unit, no wildcards.
#   SOURCES is what every board compiles; LINUX_SOURCES is added for the
#   Linux boards only: the board steps and the Linux framebuffer and
#   touchscreen, which the windows board replaces with the Windows branch of
#   panel.c.  One shared list, so the boards' file sets cannot drift apart.
# ----------------------------------------------------------------------------
SOURCES="
main.c
log.c
pixfmt.c
panel.c
font.c
fontdata.c
png.c
form.c
"

LINUX_SOURCES="
board.c
framebuffer.c
input.c
"

# ----------------------------------------------------------------------------
#   Target selection.
# ----------------------------------------------------------------------------
TARGET="${1:-sunxi}"

# ----------------------------------------------------------------------------
#   Common warning / language flags for every target: the C coding rules'
#   full set (-pedantic: no compiler extensions; the prototype, cast-qual,
#   declaration-after-statement and VLA warnings catch the rules' bans as
#   the code compiles), plus -Wpointer-arith, and the build must print no
#   warning at all.  The Linux boards add _GNU_SOURCE, defined on the
#   command line (before any header is read) so the POSIX/Linux APIs -
#   sigaction, sigprocmask, ppoll, clock_gettime, mmap, evdev - are visible
#   under the strict -std=c99 mode; the windows board needs none of them.
# ----------------------------------------------------------------------------
CFLAGS_COMMON="-std=c99 -pedantic -O2 -Wall -Wextra -Wshadow -Wstrict-prototypes -Wmissing-prototypes -Wcast-qual -Wdeclaration-after-statement -Wvla -Wpointer-arith"
CFLAGS_LINUX="$CFLAGS_COMMON -D_GNU_SOURCE"

# The libraries linked after the sources; only the windows board names any.
LDLIBS=""

# ----------------------------------------------------------------------------
#   Assemble the compiler command line for the chosen target.
# ----------------------------------------------------------------------------
case "$TARGET" in
    sunxi)
        # The printer's panel: the ARM cross compiler and its readelf.
        CC="arm-linux-gnueabihf-gcc"
        READELF="arm-linux-gnueabihf-readelf"
        # ARMv7-A hard-float NEON, statically linked into one self-contained
        # ELF, with the sunxi board's steps (board.c) compiled in.
        CFLAGS="$CFLAGS_LINUX -DFBM_BOARD_SUNXI -march=armv7-a -mfpu=neon-vfpv4 -mfloat-abi=hard -static"
        BOARD_SOURCES="$SOURCES $LINUX_SOURCES"
        OUT_BIN="$OUT_DIR/fbmorden-sunxi"
        ;;
    native)
        # This machine: the host compiler and its readelf.
        CC="gcc"
        READELF="readelf"
        # Native host build of the generic board (plain fbdev, no board
        # steps); dynamic is fine here - this target is for working on the
        # program, not for deployment.
        CFLAGS="$CFLAGS_LINUX -DFBM_BOARD_GENERIC"
        BOARD_SOURCES="$SOURCES $LINUX_SOURCES"
        OUT_BIN="$OUT_DIR/fbmorden-native"
        ;;
    windows)
        # The windows test window, cross-compiled: the mingw-w64 x86_64
        # compiler, and its objdump for the report (a PE file has no
        # readelf).  The same program build.bat makes on Windows: the
        # Windows branch of panel.c instead of the Linux sources, GDI and
        # the window functions linked from Windows' own DLLs, and MinGW's
        # own libraries linked statically so the .exe needs nothing else.
        # This compiler links the C runtime Windows has always carried,
        # msvcrt.dll, where build.bat's WinLibs gcc links the UCRT - the
        # program uses nothing that differs between the two.
        CC="x86_64-w64-mingw32-gcc"
        OBJDUMP="x86_64-w64-mingw32-objdump"
        CFLAGS="$CFLAGS_COMMON -DFBM_BOARD_WINDOWS -static"
        LDLIBS="-lgdi32 -luser32 -lkernel32"
        BOARD_SOURCES="$SOURCES"
        OUT_BIN="$OUT_DIR/fbmorden-windows.exe"
        ;;
    *)
        # Anything else: refuse it, naming the three targets there are.
        echo "build.sh: unknown target '$TARGET' (use 'sunxi', 'native' or 'windows')" >&2
        exit 2
        ;;
esac

# ----------------------------------------------------------------------------
#   Verify the compiler exists before trying to use it.
# ----------------------------------------------------------------------------
if ! command -v "$CC" >/dev/null 2>&1; then
    # Not installed, or not on PATH: nothing can be built.
    echo "build.sh: compiler '$CC' not found in PATH" >&2
    exit 3
fi

# The output folder, made only now that the target and its compiler are
# known good, so a refused build leaves nothing behind.
if ! mkdir -p "$OUT_DIR"; then
    # Cannot make it (its own message is above): nowhere to put the binary.
    echo "build.sh: cannot make the output folder '$OUT_DIR'" >&2
    exit 4
fi

# ----------------------------------------------------------------------------
#   Build the source path list from the explicit names.
# ----------------------------------------------------------------------------
SRC_PATHS=""
for f in $BOARD_SOURCES; do
    # One source file per iteration, as named in the lists above.
    SRC_PATHS="$SRC_PATHS $SRC_DIR/$f"
done

# Say what is about to run, so a failed build's output shows the command.
echo "build.sh: target=$TARGET  cc=$CC"
echo "build.sh: $CC $CFLAGS -o $OUT_BIN <sources>"

# ----------------------------------------------------------------------------
#   Compile and link in one pass; the libraries come after the sources, as
#   the linker resolves them in order.
# ----------------------------------------------------------------------------
# shellcheck disable=SC2086
"$CC" $CFLAGS -o "$OUT_BIN" $SRC_PATHS $LDLIBS
RC=$?

if [ "$RC" -ne 0 ]; then
    # The compiler or linker failed (its own messages are above): pass its
    # exit code on.
    echo "build.sh: BUILD FAILED (rc=$RC)" >&2
    exit "$RC"
fi

# Built: say where the binary is.
echo "build.sh: built $OUT_BIN"

# ----------------------------------------------------------------------------
#   Post-build report (does not need the target device).  Printed for the
#   reader to check; nothing here changes the exit code.
# ----------------------------------------------------------------------------
# What the linker made: word size, architecture, and static or dynamic.
echo "----- file -----"
file "$OUT_BIN"

if [ "$TARGET" = "sunxi" ]; then
    # The printer build: show its ARM attributes and its shared-library list.

    # The CPU architecture and float ABI tags; a missing tag prints nothing.
    echo "----- readelf -A (CPU arch / float ABI) -----"
    "$READELF" -A "$OUT_BIN" 2>/dev/null | grep -E "Tag_CPU_arch|Tag_ABI_VFP_args|Tag_FP_arch" || true

    # A static build names no shared library, so any NEEDED line means the
    # link was not static.  It is printed, not treated as a failure.
    echo "----- readelf -d (dynamic NEEDED - should be empty for a static build) -----"
    if "$READELF" -d "$OUT_BIN" 2>/dev/null | grep -q "NEEDED"; then
        # Dynamic entries present: print them for the reader.
        "$READELF" -d "$OUT_BIN" 2>/dev/null | grep "NEEDED"
    else
        # None: the binary is fully static, as intended.
        echo "(no NEEDED entries - statically linked)"
    fi
fi

if [ "$TARGET" = "windows" ]; then
    # The windows build: the DLLs it imports, which should be Windows' own
    # only (GDI32, USER32, KERNEL32 and the C runtime) - none of MinGW's.
    echo "----- objdump -p (imported DLLs - Windows' own only) -----"
    "$OBJDUMP" -p "$OUT_BIN" 2>/dev/null | grep "DLL Name" || true
fi

# Built and reported: success.
echo "build.sh: OK"
exit 0
