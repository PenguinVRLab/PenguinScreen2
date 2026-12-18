@echo off
rem PenguinScreen2 - Windows VR launcher (double-click shim).
rem Every decision lives in launch-vr-session.ps1 beside this file: it checks
rem the active OpenXR runtime (SteamVR is the supported one), then starts
rem pscreen2-qt.exe (VR is built into it) with --vr, waits for it, and pauses
rem itself when there is something to read. This shim only runs it with the
rem execution policy bypassed for this one process; a game file dropped onto
rem this .bat is passed through.
powershell.exe -NoProfile -ExecutionPolicy Bypass -File "%~dp0launch-vr-session.ps1" %*
set RC=%ERRORLEVEL%
if not "%RC%"=="0" (
  echo.
  echo launch-vr-session.ps1 exited with code %RC%
  pause
)
exit /b %RC%
