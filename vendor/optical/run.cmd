@echo off
setlocal EnableExtensions DisableDelayedExpansion
if not exist "%~dp0QFT512_CCD6_SixViews.exe" (
    echo Extract the Windows package before running this launcher. 1>&2
    exit /b 1
)
start "" /b /wait /affinity FFFF0000 "%~dp0QFT512_CCD6_SixViews.exe" --side 1080 --view qft --csv "%USERPROFILE%\QFT512_CCD6_SixViews_Timings.csv"
exit /b %errorlevel%
