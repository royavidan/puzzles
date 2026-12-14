@echo off
setlocal
set "PATH=C:\MinGW\mingw64\bin;%PATH%"

set "TARGET=%~1"
if "%TARGET%"=="" set "TARGET=puzzles"

cmake -B build -G Ninja -DCMAKE_C_COMPILER=C:/MinGW/mingw64/bin/gcc.exe -DCMAKE_CXX_COMPILER=C:/MinGW/mingw64/bin/g++.exe
if errorlevel 1 exit /b %errorlevel%

cmake --build build --target %TARGET%
if errorlevel 1 exit /b %errorlevel%
