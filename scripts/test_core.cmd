@echo off
setlocal
cd /d "%~dp0.."
set "USB_ARCH=%~1"
if not defined USB_ARCH set "USB_ARCH=x64"
for /f "usebackq tokens=*" %%i in (`"%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "USB_VS=%%i"
call "%USB_VS%\VC\Auxiliary\Build\vcvarsall.bat" %USB_ARCH% >nul
cl /nologo /O2 /MT /utf-8 /std:c++17 /EHsc /DUNICODE /D_UNICODE /DNOMINMAX /D_WIN32_WINNT=0x0601 /Ithird_party\zlib /Ithird_party\zstd\lib tests\core_tests.cpp /Fo"build\%USB_ARCH%\core_tests.obj" /Fe"build\%USB_ARCH%\CoreTests.exe" /link "build\%USB_ARCH%\common.obj" "build\%USB_ARCH%\disk.obj" "build\%USB_ARCH%\image.obj" "build\%USB_ARCH%\filesystem.obj" "build\%USB_ARCH%\compression.lib" bcrypt.lib setupapi.lib advapi32.lib shell32.lib user32.lib ole32.lib
if errorlevel 1 exit /b 1
"build\%USB_ARCH%\CoreTests.exe" "build\core-%USB_ARCH%"
exit /b %ERRORLEVEL%
