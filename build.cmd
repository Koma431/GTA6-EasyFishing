@echo off
setlocal

set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if not exist "%VSWHERE%" (
    echo ERROR: vswhere.exe not found. Install Visual Studio or Build Tools with C++ x64 workload.
    exit /b 1
)

for /f "usebackq tokens=*" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do (
    set "VSINSTALL=%%i"
)

if not defined VSINSTALL (
    echo ERROR: Visual Studio with C++ x64 toolset not found.
    exit /b 1
)

call "%VSINSTALL%\VC\Auxiliary\Build\vcvars64.bat" >nul
if errorlevel 1 exit /b 1

pushd "%~dp0"
cl /nologo /O2 /LD /EHsc /MT /W4 /WX /D_CRT_SECURE_NO_WARNINGS EasyFishing.cpp /Fe:EasyFishing.asi /link /OPT:REF /OPT:ICF
set "ERR=%errorlevel%"
popd

if not "%ERR%"=="0" exit /b %ERR%
echo Build succeeded: %~dp0EasyFishing.asi
