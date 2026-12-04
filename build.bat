@echo off
setlocal enabledelayedexpansion

set "CMAKE=C:\Users\Kuarzo\AppData\Local\Programs\CMake\bin\cmake.exe"
if not exist "%CMAKE%" set "CMAKE=cmake"

set "ROOT=%~dp0"
set "SRC=%ROOT%Donut-Samples"
set "BUILD=%ROOT%build"

echo === Locating fxc.exe ===
set "FXC="
for /f "delims=" %%i in ('where.exe /r "C:\Program Files (x86)\Windows Kits" fxc.exe 2^>nul') do (
    echo %%i | findstr /i "\\x64\\" >nul && if not defined FXC set "FXC=%%i"
)
if not defined FXC (
    echo ERROR: fxc.exe not found in Windows Kits
    exit /b 1
)
echo fxc: %FXC%

echo === Configuring ===
"%CMAKE%" -S "%SRC%" -B "%BUILD%" -G "Visual Studio 17 2022" -A x64 -DSHADERMAKE_FXC_PATH="%FXC%" -DSHADERMAKE_FIND_SLANG=ON -DSHADERMAKE_SLANG_VERSION=2026.23
if errorlevel 1 (
    echo ERROR: configure failed
    exit /b 1
)

echo === Applying dxcompiler 1.9 fix next to slangc ===
set "SLANGBIN=%BUILD%\_deps\slang-src\bin"
set "DXCBIN=%BUILD%\_deps\dxc-src\bin\x64"
if exist "%DXCBIN%\dxcompiler.dll" copy /Y "%DXCBIN%\dxcompiler.dll" "%SLANGBIN%\" >nul
if exist "%DXCBIN%\dxil.dll" copy /Y "%DXCBIN%\dxil.dll" "%SLANGBIN%\" >nul

echo === Building editor ===
"%CMAKE%" --build "%BUILD%" --target editor --config Release -j 8
if errorlevel 1 (
    echo ERROR: editor build failed
    exit /b 1
)

echo === Building feature_demo ===
"%CMAKE%" --build "%BUILD%" --target feature_demo --config Release -j 8
if errorlevel 1 (
    echo ERROR: feature_demo build failed
    exit /b 1
)

echo.
echo === DONE ===
echo Binaries in: %ROOT%Donut-Samples\bin
echo   editor.exe
echo   feature_demo.exe
endlocal