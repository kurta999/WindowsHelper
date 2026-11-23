@echo off
call "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat" >nul 2>&1
ninja -C build\cmake-app-ninja -j6 windowshelper_can 2>&1
