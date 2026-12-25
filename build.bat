@echo off
rem ---------------------------------------------------------------------------
rem   SPDX-License-Identifier: GPL-2.0-or-later
rem   Copyright (c) 2026 B. C. Services
rem ---------------------------------------------------------------------------
rem   build.bat - build fbMorden for every board, from Windows
rem
rem   The top-level build.  Each target is a board:
rem
rem       build.bat            all three below, in this order
rem       build.bat windows    the windows board: a test window on this
rem                            machine, sized by --window, the mouse as the
rem                            finger -> build\fbmorden-windows.exe
rem       build.bat sunxi      the sunxi board (the Centauri 2's panel):
rem                            static ARMv7 -> build/fbmorden-sunxi
rem       build.bat native     the generic Linux board, built for this
rem                            machine's Linux -> build/fbmorden-native
rem
rem   The windows board is compiled here, with the gcc on PATH (a MinGW-w64
rem   gcc).  The Linux boards are compiled by build.sh beside this script,
rem   which this script calls through WSL: their cross compiler lives there.
rem
rem   The source list is EXPLICIT: every .c file the windows board compiles
rem   is named below, one to a line, so removing one fails the build and
rem   adding one is deliberate.  The windows board leaves out board.c (the
rem   Linux boards' steps), framebuffer.c and input.c (Linux devices): its
rem   whole display is the Windows branch of panel.c.  A running copy of
rem   fbmorden-windows.exe is stopped first, or the link could not replace
rem   it.
rem
rem   Exit codes: 0 every target built, 1 a target failed or a tool it needs
rem   is missing (gcc on PATH, or WSL; the message above says which), 2
rem   unknown target.
rem ---------------------------------------------------------------------------

setlocal

rem Work from this script's own folder; every path below is relative to it,
rem and a popd at every exit gives the caller's folder back.
pushd "%~dp0"

rem The target named on the command line; all when none is given.
set "FBM_TARGET=%~1"

if "%FBM_TARGET%"=="" (
    set "FBM_TARGET=all"
)

rem The flags every windows build uses: the C99 language with no compiler
rem extensions (-pedantic), the C coding rules' full warning set (the same
rem as build.sh's, which fbMorden builds clean under), the board, and
rem MinGW's own libraries linked in, so the .exe runs on a machine with no
rem MinGW installed (its C runtime is Windows' own Universal CRT, part of
rem Windows 10 and later).
set "FBM_CFLAGS=-std=c99 -pedantic -O2 -Wall -Wextra -Wshadow -Wstrict-prototypes -Wmissing-prototypes -Wcast-qual -Wdeclaration-after-statement -Wvla -Wpointer-arith -DFBM_BOARD_WINDOWS -static"

if /i "%FBM_TARGET%"=="all" goto :BUILD_ALL
if /i "%FBM_TARGET%"=="windows" goto :BUILD_WINDOWS_ONLY
if /i "%FBM_TARGET%"=="sunxi" goto :BUILD_LINUX_ONLY
if /i "%FBM_TARGET%"=="native" goto :BUILD_LINUX_ONLY

rem Anything else: refuse it, naming the targets there are.
echo build.bat: unknown target '%FBM_TARGET%' (use all, windows, sunxi or native) 1>&2
popd
exit /b 2

:BUILD_ALL
rem Every board, the windows one first; the first failure stops the rest.
call :WINDOWS
if errorlevel 1 goto :FAILED
call :LINUX sunxi
if errorlevel 1 goto :FAILED
call :LINUX native
if errorlevel 1 goto :FAILED
goto :SUCCEEDED

:BUILD_WINDOWS_ONLY
rem The windows board alone.
call :WINDOWS
if errorlevel 1 goto :FAILED
goto :SUCCEEDED

:BUILD_LINUX_ONLY
rem One Linux board, through build.sh.
call :LINUX %FBM_TARGET%
if errorlevel 1 goto :FAILED
goto :SUCCEEDED

rem ---------------------------------------------------------------------------
rem   :WINDOWS - compiles the windows board into build\fbmorden-windows.exe.
rem   Returns with errorlevel 0 when built, 3 when gcc is missing, else
rem   gcc's own code.
rem ---------------------------------------------------------------------------
:WINDOWS
where gcc >nul 2>&1
if errorlevel 1 (
    echo build.bat: gcc not found on PATH ^(a MinGW-w64 gcc is needed for the windows board^) 1>&2
    exit /b 3
)

rem A running copy holds the .exe open; stop it so the link can replace it.
taskkill /f /im fbmorden-windows.exe >nul 2>&1

if not exist build mkdir build

echo build.bat: target=windows  cc=gcc
gcc %FBM_CFLAGS% -o build\fbmorden-windows.exe ^
    src\main.c ^
    src\log.c ^
    src\pixfmt.c ^
    src\panel.c ^
    src\font.c ^
    src\fontdata.c ^
    src\png.c ^
    src\form.c ^
    -lgdi32 -luser32 -lkernel32
if errorlevel 1 (
    echo build.bat: windows BUILD FAILED 1>&2
    exit /b 1
)

echo build.bat: built build\fbmorden-windows.exe
exit /b 0

rem ---------------------------------------------------------------------------
rem   :LINUX board - builds one Linux board with build.sh, through WSL, in
rem   this same folder.  Returns with build.sh's own exit code, or 3 when
rem   WSL is missing.
rem ---------------------------------------------------------------------------
:LINUX
where wsl >nul 2>&1
if errorlevel 1 (
    echo build.bat: wsl not found ^(the Linux boards are built in WSL^) 1>&2
    exit /b 3
)

wsl bash build.sh %1
exit /b %errorlevel%

:FAILED
rem A target failed; its own message is above.
echo.
echo ============================================
echo  BUILD FAILED
echo ============================================
popd
exit /b 1

:SUCCEEDED
rem Every target asked for built.
echo.
echo ============================================
echo  BUILD SUCCESSFUL
echo ============================================
popd
exit /b 0
