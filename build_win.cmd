@echo off
setlocal
pushd "%~dp0"
call "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat" >nul
if errorlevel 1 (popd & exit /b 1)

set "NINJA=C:\Program Files\Microsoft Visual Studio\2022\Community\Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja\ninja.exe"

python scripts\gen_ninja.py
if errorlevel 1 (popd & exit /b 1)

"%NINJA%" -f build\build.ninja -j 24
if errorlevel 1 (popd & exit /b 1)

copy /Y "deps\sdl3\SDL3-3.2.10\lib\x64\SDL3.dll" "build\" >nul
if errorlevel 1 (popd & exit /b 1)

if not exist "build\osd\" mkdir "build\osd"
copy /Y "assets\osd\BTFL_000.bmp" "build\osd\BTFL_000.bmp" >nul
if errorlevel 1 (popd & exit /b 1)

if exist "deps\ffmpeg\ffmpeg.exe" (
  copy /Y "deps\ffmpeg\ffmpeg.exe" "build\" >nul
  if errorlevel 1 (popd & exit /b 1)
)

if not exist "dist\" mkdir "dist"
copy /Y "build\fpv-quadrx.exe" "dist\" >nul
if errorlevel 1 (popd & exit /b 1)
copy /Y "deps\sdl3\SDL3-3.2.10\lib\x64\SDL3.dll" "dist\" >nul
if errorlevel 1 (popd & exit /b 1)
if not exist "dist\osd\" mkdir "dist\osd"
copy /Y "assets\osd\BTFL_000.bmp" "dist\osd\BTFL_000.bmp" >nul
if errorlevel 1 (popd & exit /b 1)
if exist "deps\ffmpeg\ffmpeg.exe" (
  copy /Y "deps\ffmpeg\ffmpeg.exe" "dist\" >nul
  if errorlevel 1 (popd & exit /b 1)
)
if exist "deps\ffmpeg\LICENSE.txt" (
  copy /Y "deps\ffmpeg\LICENSE.txt" "dist\ffmpeg-LICENSE.txt" >nul
)

echo BUILD SUCCEEDED
popd
exit /b 0
