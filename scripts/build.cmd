@echo off
setlocal EnableExtensions
cd /d "%~dp0.."
set "USB_ARCH=%~1"
if not defined USB_ARCH set "USB_ARCH=x64"
if /i not "%USB_ARCH%"=="x64" if /i not "%USB_ARCH%"=="x86" exit /b 2
for /f "usebackq tokens=*" %%i in (`"%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "USB_VS=%%i"
if not defined USB_VS exit /b 2
call "%USB_VS%\VC\Auxiliary\Build\vcvarsall.bat" %USB_ARCH% >nul
if errorlevel 1 exit /b 2
set "USB_OUT=build\%USB_ARCH%"
if not exist "%USB_OUT%" mkdir "%USB_OUT%"
set "USB_CFLAGS=/nologo /O2 /MT /utf-8 /W3 /D_CRT_SECURE_NO_WARNINGS /DWINVER=0x0601 /D_WIN32_WINNT=0x0601 /DUNICODE /D_UNICODE /DNOMINMAX /Ithird_party\zlib /Ithird_party\zstd\lib /D_WIN32_WINNT=0x0601"
if exist "%USB_OUT%\compression.lib" goto compiled_libs
cl %USB_CFLAGS% /c third_party\zlib\*.c /Fo"%USB_OUT%\\"
if errorlevel 1 exit /b 1
cl %USB_CFLAGS% /DZSTD_DISABLE_ASM /c third_party\zstd\lib\common\*.c third_party\zstd\lib\compress\*.c third_party\zstd\lib\decompress\*.c /Fo"%USB_OUT%\\"
if errorlevel 1 exit /b 1
lib /nologo /out:"%USB_OUT%\compression.lib" "%USB_OUT%\*.obj"
if errorlevel 1 exit /b 1
:compiled_libs
rc /nologo /c65001 /fo "%USB_OUT%\app.res" resources\app.rc
if errorlevel 1 exit /b 1
cl %USB_CFLAGS% /std:c++17 /EHsc /guard:cf /Zi /c src\common.cpp src\disk.cpp src\image.cpp src\filesystem.cpp src\browser.cpp src\iso.cpp src\cli.cpp src\app.cpp /Fo"%USB_OUT%\\" /Fd"%USB_OUT%\compile.pdb"
if errorlevel 1 exit /b 1
link /nologo /OUT:"%USB_OUT%\SoftBlogUSBImage.exe" /PDB:"%USB_OUT%\SoftBlogUSBImage.pdb" /DEBUG:FULL /SUBSYSTEM:WINDOWS,6.01 /DYNAMICBASE /NXCOMPAT /GUARD:CF /Brepro "%USB_OUT%\common.obj" "%USB_OUT%\disk.obj" "%USB_OUT%\image.obj" "%USB_OUT%\filesystem.obj" "%USB_OUT%\browser.obj" "%USB_OUT%\iso.obj" "%USB_OUT%\cli.obj" "%USB_OUT%\app.obj" "%USB_OUT%\app.res" "%USB_OUT%\compression.lib" kernel32.lib user32.lib gdi32.lib comctl32.lib comdlg32.lib shell32.lib shlwapi.lib setupapi.lib advapi32.lib bcrypt.lib ole32.lib oleaut32.lib uuid.lib propsys.lib
if errorlevel 1 exit /b 1
if not exist "%USB_OUT%\locales" mkdir "%USB_OUT%\locales"
copy /y locales\*.ini "%USB_OUT%\locales\" >nul
echo Built %USB_OUT%\SoftBlogUSBImage.exe
exit /b 0
