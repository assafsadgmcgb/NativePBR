@echo off
setlocal
cd /d "%~dp0"
if "%~1"=="" exit /b 2
call "C:\Program Files\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat" || exit /b 1
pwsh.exe -NoProfile -File tools\Build-Plugin.ps1 -ReferenceShaderDirectory "%~f1"
exit /b %ERRORLEVEL%
