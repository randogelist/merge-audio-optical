@echo off
setlocal EnableExtensions DisableDelayedExpansion
cd /d "%~dp0"
set "OA_EXE=%~dp0OpticalAudio.exe"
if not exist "%OA_EXE%" set "OA_EXE=%~dp0build\OpticalAudio.exe"
if not exist "%OA_EXE%" (
    echo OpticalAudio.exe was not found. 1>&2
    echo Download the Windows package from this repository's Actions artifacts, 1>&2
    echo or run build.cmd with Zig 0.14.1, CMake, Ninja and Python installed. 1>&2
    pause
    exit /b 1
)
"%OA_EXE%" --csv "%USERPROFILE%\OpticalAudio_Timings.csv" %*
set "OA_RESULT=%ERRORLEVEL%"
echo.
echo Optical-audio runner exit code: %OA_RESULT%
pause
exit /b %OA_RESULT%
