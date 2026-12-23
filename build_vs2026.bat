@echo off
REM Runs build_win.bat with the CMake bundled in Visual Studio 2026 on PATH,
REM against the dependencies built in ..\FangornSlicer-2.5.4.
REM   build_vs2026.bat -s           generate build\FangornSlicer.slnx and build FangornSlicer
REM   build_vs2026.bat -s --tests   the same, with the unit tests
setlocal
set "VSROOT="
set "PATH=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer;%PATH%"
for /f "usebackq delims=" %%i in (`vswhere.exe -latest -version "[18.0,19.0)" -products * -property installationPath`) do set "VSROOT=%%i"
if not defined VSROOT (
    echo Visual Studio 2026 was not found.
    exit /b 1
)
set "PATH=%VSROOT%\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin;%~dp0..\FangornSlicer-2.5.4\strawberry-perl\perl\bin;%PATH%"
for %%p in ("%~dp0..\FangornSlicer-2.5.4\FangornSlicer-main\deps\build") do set "DEPS=%%~fp"
call "%~dp0build_win.bat" --vs 2026 --deps-dir "%DEPS%" %*
exit /b %errorlevel%
