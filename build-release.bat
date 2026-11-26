@echo off
setlocal EnableExtensions DisableDelayedExpansion
rem Set VCPKG_ROOT to use a separate vcpkg installation.
rem Set WINDOWSHELPER_MOSQUITTO_DIR to reuse an extracted Mosquitto 2.1.4 runtime.
pushd "%~dp0" || exit /b 1
set "WH_ROOT=%CD%"
set "WH_EXIT=1"
set "WH_BUILD_DIR="

set "WH_VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if not exist "%WH_VSWHERE%" (
    >&2 echo Install Visual Studio 2022 or newer with the Desktop development with C++ workload.
    goto :finish
)
set "WH_VS="
set "WH_GENERATOR="
for /f "usebackq tokens=1,* delims=:" %%A in (`"%WH_VSWHERE%" -latest -products * -version [17.0^,19.0^) -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64`) do (
    if "%%A"=="installationPath" for /f "tokens=*" %%P in ("%%B") do set "WH_VS=%%P"
    if "%%A"=="installationVersion" for /f "tokens=1 delims=. " %%V in ("%%B") do (
        if "%%V"=="18" set "WH_GENERATOR=Visual Studio 18 2026"
        if "%%V"=="17" set "WH_GENERATOR=Visual Studio 17 2022"
    )
)
if not defined WH_GENERATOR (
    >&2 echo Visual Studio with the x64 C++ tools was not found.
    goto :finish
)

set "WH_CMAKE=%WH_VS%\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe"
if not exist "%WH_CMAKE%" (
    where cmake.exe >nul 2>&1 || (
        >&2 echo Install CMake or add it to PATH.
        goto :finish
    )
    set "WH_CMAKE=cmake.exe"
)

if not defined VCPKG_ROOT if exist "%WH_ROOT%\vcpkg\scripts\buildsystems\vcpkg.cmake" set "VCPKG_ROOT=%WH_ROOT%\vcpkg"
if not defined VCPKG_ROOT set "VCPKG_ROOT=%WH_VS%\VC\vcpkg"
if not exist "%VCPKG_ROOT%\scripts\buildsystems\vcpkg.cmake" (
    >&2 echo Set VCPKG_ROOT to a vcpkg installation.
    goto :finish
)
rem An existing x64-windows package set can be reused without modifying it.
set "WH_VCPKG_MODE=ON"
if exist "%VCPKG_ROOT%\installed\x64-windows\share\wxwidgets\wxWidgetsConfig.cmake" if exist "%VCPKG_ROOT%\installed\x64-windows\share\eclipse-paho-mqtt-c\eclipse-paho-mqtt-cConfig.cmake" set "WH_VCPKG_MODE=OFF"

set "WH_REVISION=local"
for /f %%H in ('git rev-parse --short HEAD 2^>nul') do set "WH_REVISION=%%H"
set "WH_RUN=%WH_REVISION%-%RANDOM%-%RANDOM%"
set "WH_DEST=%WH_ROOT%\bin\WindowsHelper-Release-%WH_RUN%"
if exist "%WH_ROOT%\build\release-%WH_RUN%" goto :finish
mkdir "%WH_ROOT%\build\release-%WH_RUN%" || goto :finish
set "WH_BUILD_DIR=%WH_ROOT%\build\release-%WH_RUN%"
set "WH_STAGE=%WH_BUILD_DIR%\package"
set "VCPKG_DOWNLOADS=%WH_BUILD_DIR%\downloads"
set "VCPKG_BINARY_SOURCES=clear;default,read"

if not defined WINDOWSHELPER_MOSQUITTO_DIR call :get_mosquitto || goto :finish

echo Building WindowsHelper x64 Release from %WH_REVISION%...
"%WH_CMAKE%" -S "%WH_ROOT%" -B "%WH_BUILD_DIR%" -G "%WH_GENERATOR%" -A x64 ^
    "-DCMAKE_GENERATOR_INSTANCE=%WH_VS%" "-DCMAKE_TOOLCHAIN_FILE=%VCPKG_ROOT%\scripts\buildsystems\vcpkg.cmake" ^
    -DVCPKG_TARGET_TRIPLET=x64-windows -DVCPKG_MANIFEST_MODE=%WH_VCPKG_MODE% ^
    "-DVCPKG_INSTALL_OPTIONS=--x-buildtrees-root=%WH_BUILD_DIR%\buildtrees;--x-packages-root=%WH_BUILD_DIR%\packages" ^
    "-DWINDOWSHELPER_MOSQUITTO_DIR=%WINDOWSHELPER_MOSQUITTO_DIR%" -DBUILD_TESTING=OFF || goto :finish
"%WH_CMAKE%" --build "%WH_BUILD_DIR%" --config Release --target WindowsHelper --parallel 6 || goto :finish

echo Staging WindowsHelper and its runtime files...
mkdir "%WH_STAGE%\Graphs" || goto :finish
mkdir "%WH_STAGE%\macro_images" || goto :finish
set "WH_OUTPUT=%WH_BUILD_DIR%\Release"
for %%F in (WindowsHelper.exe WindowsHelperCan.dll WindowsHelperModbus.dll WindowsHelperMqtt.dll WindowsHelperProtocolServers.dll) do (
    if not exist "%WH_OUTPUT%\%%F" (
        >&2 echo Missing build output %%F.
        goto :finish
    )
)
copy /y "%WH_OUTPUT%\WindowsHelper.exe" "%WH_STAGE%\" >nul || goto :finish
copy /y "%WH_OUTPUT%\*.dll" "%WH_STAGE%\" >nul || goto :finish
"%WH_CMAKE%" -E copy_directory "%WH_OUTPUT%\mosquitto" "%WH_STAGE%\mosquitto" || goto :finish
for %%F in (Alarms.xml Cmds.xml DataSender.xml FrameMapping.xml Modbus.xml RxList.xml TxList.xml settings.example.ini ^
    Graphs\B.html Graphs\CO.html Graphs\G.html Graphs\Pressure.html Graphs\R.html Graphs\UV.html ^
    Graphs\Chart.min.js.download Graphs\template.html Graphs\utils.js.download macro_images\gmail.png) do (
    copy /y "%WH_ROOT%\%%F" "%WH_STAGE%\%%F" >nul || goto :finish
)

powershell.exe -NoProfile -NonInteractive -Command "$ErrorActionPreference = 'Stop'; $root = (Resolve-Path -LiteralPath $env:WH_ROOT).Path; $bin = Join-Path $root 'bin'; if (-not (Test-Path -LiteralPath $bin)) { New-Item -ItemType Directory -Path $bin | Out-Null }; $binItem = Get-Item -LiteralPath $bin; $stage = (Resolve-Path -LiteralPath $env:WH_STAGE).Path; if (-not $binItem.PSIsContainer -or ($binItem.Attributes -band [IO.FileAttributes]::ReparsePoint) -or (Split-Path -Parent $env:WH_DEST) -ne $binItem.FullName -or -not $stage.StartsWith(($root + '\build\release-'), [StringComparison]::OrdinalIgnoreCase) -or (Test-Path -LiteralPath $env:WH_DEST)) { throw 'Unexpected deployment path' }; Move-Item -LiteralPath $stage -Destination $env:WH_DEST" || goto :finish
echo Deployed to "%WH_DEST%"
set "WH_EXIT=0"
goto :finish

:get_mosquitto
set "WH_7Z=%ProgramFiles%\7-Zip\7z.exe"
if not exist "%WH_7Z%" (
    where 7z.exe >nul 2>&1 || (
        >&2 echo Install 7-Zip or set WINDOWSHELPER_MOSQUITTO_DIR to an extracted Mosquitto 2.1.4 runtime.
        exit /b 1
    )
    set "WH_7Z=7z.exe"
)
echo Downloading the pinned Mosquitto runtime...
set "WH_MOSQUITTO_INSTALLER=%WH_BUILD_DIR%\mosquitto-2.1.4-x64.exe"
curl.exe --fail --silent --show-error --location --retry 2 --output "%WH_MOSQUITTO_INSTALLER%" ^
    "https://mosquitto.org/files/binary/win64/mosquitto-2.1.4-install-windows-x64.exe" || exit /b 1
set "WH_HASH="
"%WH_CMAKE%" -E sha256sum "%WH_MOSQUITTO_INSTALLER%" > "%WH_BUILD_DIR%\mosquitto.sha256" || exit /b 1
for /f "usebackq tokens=1" %%H in ("%WH_BUILD_DIR%\mosquitto.sha256") do set "WH_HASH=%%H"
if /i not "%WH_HASH%"=="034017C8F8E3B5B86BDBD971F6C5184370311058E4DE7B96A0F10204BBB9E7C8" (
    >&2 echo Mosquitto installer checksum mismatch.
    exit /b 1
)
set "WINDOWSHELPER_MOSQUITTO_DIR=%WH_BUILD_DIR%\mosquitto-runtime"
"%WH_7Z%" x "%WH_MOSQUITTO_INSTALLER%" "-o%WINDOWSHELPER_MOSQUITTO_DIR%" -y -bso0
exit /b %ERRORLEVEL%

:finish
if defined WH_BUILD_DIR (
    powershell.exe -NoProfile -NonInteractive -Command "$ErrorActionPreference = 'Stop'; $base = Get-Item -LiteralPath (Join-Path $env:WH_ROOT 'build'); $dir = Get-Item -LiteralPath $env:WH_BUILD_DIR; if ($dir.Parent.FullName -ne $base.FullName -or $dir.Name -notlike 'release-*' -or (($base.Attributes -bor $dir.Attributes) -band [IO.FileAttributes]::ReparsePoint)) { throw 'Unexpected temporary build path' }; Remove-Item -LiteralPath $dir.FullName -Recurse -Force"
    if errorlevel 1 (
        >&2 echo Could not clean up "%WH_BUILD_DIR%".
        set "WH_EXIT=1"
    )
)
popd
exit /b %WH_EXIT%
