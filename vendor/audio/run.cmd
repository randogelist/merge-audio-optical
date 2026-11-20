@echo off
setlocal DisableDelayedExpansion
set "XY400_RATE_LAUNCHER=%~f0"
"%~dp0XY400_Trio_RateSigma.exe" %*
exit /b %errorlevel%
