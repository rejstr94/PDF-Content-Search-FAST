@echo off
echo === PDF Content Search kompilieren ===
echo.

set GCC=C:\msys64\mingw64\bin\gcc.exe
set GPP=C:\msys64\mingw64\bin\g++.exe
set PATH=C:\msys64\mingw64\bin;%PATH%

if not exist "%GCC%" (
    echo FEHLER: GCC nicht gefunden unter %GCC%
    pause
    exit /b 1
)

echo [1/3] Kompiliere poppler_wrapper.cpp ...
"%GPP%" -std=c++17 -O2 -c poppler_wrapper.cpp -o poppler_wrapper.o ^
    -IC:\msys64\mingw64\include\poppler\cpp ^
    -IC:\msys64\mingw64\include\poppler
if %ERRORLEVEL% NEQ 0 goto :fail

echo [2/3] Kompiliere main.c ...
"%GCC%" -std=c99 -O2 -c main.c -o main.o
if %ERRORLEVEL% NEQ 0 goto :fail

echo [3/3] Linke PDFContentSearch.exe ...
"%GPP%" -o PDFContentSearch.exe main.o poppler_wrapper.o ^
    -lpoppler-cpp ^
    -lgdi32 -luser32 -lshell32 -lole32 -luuid -mwindows
if %ERRORLEVEL% NEQ 0 goto :fail

echo.
echo Erfolgreich kompiliert: PDFContentSearch.exe
echo.
pause
exit /b 0

:fail
echo.
echo FEHLER beim Kompilieren!
echo.
pause
exit /b 1
