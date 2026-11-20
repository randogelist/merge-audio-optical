@echo off
setlocal EnableExtensions DisableDelayedExpansion
cd /d "%~dp0"
where cmake.exe >nul 2>nul
if errorlevel 1 goto missing
where ninja.exe >nul 2>nul
if errorlevel 1 goto missing
where python.exe >nul 2>nul
if errorlevel 1 goto missing
set "OA_ZIG="
for /f "delims=" %%Z in ('where zig.exe 2^>nul') do if not defined OA_ZIG set "OA_ZIG=%%Z"
if not defined OA_ZIG goto missing
set "OA_ZIG_VERSION="
for /f "delims=" %%V in ('zig.exe version') do set "OA_ZIG_VERSION=%%V"
if not "%OA_ZIG_VERSION%"=="0.14.1" (
    echo This build requires Zig 0.14.1 on PATH. 1>&2
    exit /b 1
)
python scripts\verify_upstream.py --restore-line-endings
if errorlevel 1 exit /b 1
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=ON "-DOA_ZIG_EXECUTABLE=%OA_ZIG%"
if errorlevel 1 exit /b 1
cmake --build build --parallel 2
if errorlevel 1 exit /b 1
ctest --test-dir build --output-on-failure --no-tests=error
if errorlevel 1 exit /b 1
copy /y "build\OpticalAudio.exe" "OpticalAudio.exe" >nul
if errorlevel 1 exit /b 1
echo Built OpticalAudio.exe. Open run.cmd to start the optical-audio runner.
exit /b 0
:missing
echo Install Zig 0.14.1, CMake, Ninja and Python 3, and put them on PATH. 1>&2
exit /b 1
