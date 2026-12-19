@echo off
setlocal
pushd "%~dp0"
if not exist fabric_v5.exe (
    echo Building Fabric Lab V5 with MinGW g++...
    g++ -O3 -std=c++20 -static ../FabricLab-V4-Plus/cpp/main.cpp -lws2_32 -lshell32 -o fabric_v5.exe
    if errorlevel 1 (
        popd
        pause
        exit /b 1
    )
)
echo Fabric Lab V5 - http://127.0.0.1:8085/
fabric_v5.exe --serve 8085 --web . --open
if errorlevel 1 pause
popd
