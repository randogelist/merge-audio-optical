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
rem SHIFT scans numbered parameters but leaves the original %%* unchanged.
:OA_SCAN_ARGS
if "%~1"=="" goto OA_SELECT_LOG
if "%~1"=="--csv" goto OA_RUN_DIRECT
if "%~1"=="--help" goto OA_RUN_DIRECT
if "%~1"=="--ui-check" goto OA_RUN_DIRECT
shift
goto OA_SCAN_ARGS

:OA_SELECT_LOG
if not defined LOCALAPPDATA goto OA_TEMP_LOG
set "OA_LOG_ROOT=%LOCALAPPDATA%\OpticalAudio\Timings"
call :OA_RESERVE_LOG
if not errorlevel 1 goto OA_RUN_DEFAULT

:OA_TEMP_LOG
if not defined TEMP goto OA_LOG_FAILED
set "OA_LOG_ROOT=%TEMP%\OpticalAudio\Timings"
call :OA_RESERVE_LOG
if errorlevel 1 goto OA_LOG_FAILED

:OA_RUN_DEFAULT
echo TIMING_CSV="%OA_CSV%"
"%OA_EXE%" %* --csv "%OA_CSV%"
set "OA_RESULT=%ERRORLEVEL%"
goto OA_FINISH

:OA_RUN_DIRECT
"%OA_EXE%" %*
set "OA_RESULT=%ERRORLEVEL%"
goto OA_FINISH

:OA_LOG_FAILED
echo Could not create a writable timing file under LOCALAPPDATA or TEMP. 1>&2
echo Use run.cmd --csv "path\to\timings.csv" to choose a writable file. 1>&2
set "OA_RESULT=1"

:OA_FINISH
echo.
echo Optical-audio runner exit code: %OA_RESULT%
pause
exit /b %OA_RESULT%

:OA_RESERVE_LOG
set "OA_CSV="
set "OA_LOG_ATTEMPTS=0"
:OA_LOG_RETRY
set /a OA_LOG_ATTEMPTS+=1 >nul
set "OA_LOG_DIR=%OA_LOG_ROOT%\run_%RANDOM%_%RANDOM%"
rem A successful mkdir reserves a new directory; existing runs are never reused.
mkdir "%OA_LOG_DIR%" 2>nul
if not errorlevel 1 goto OA_PROBE_LOG
if %OA_LOG_ATTEMPTS% LSS 8 goto OA_LOG_RETRY
exit /b 1

:OA_PROBE_LOG
set "OA_CSV=%OA_LOG_DIR%\timings.csv"
(type nul > "%OA_CSV%") 2>nul
if errorlevel 1 (
    set "OA_CSV="
    exit /b 1
)
exit /b 0
