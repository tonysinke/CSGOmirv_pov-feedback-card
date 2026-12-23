@echo off
setlocal
rem Build myafx_povcard.dll (x86 / MSVC)
set SRC=%~dp0..\src\myafx_povcard.cpp
set OUT=%~dp0..\myafx_povcard.dll

if not defined VSINSTALLDIR (
  for /f "usebackq tokens=*" %%i in (`"%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set VSDIR=%%i
  if not defined VSDIR (
    echo [ERROR] Visual Studio with C++ build tools not found.
    exit /b 1
  )
  call "%VSDIR%\VC\Auxiliary\Build\vcvars32.bat"
)

cl /nologo /O2 /MT /LD /EHsc /W3 "%SRC%" /Fe:"%OUT%" /link /SUBSYSTEM:WINDOWS kernel32.lib user32.lib
if errorlevel 1 exit /b 1
del /q "%~dp0..\*.obj" 2>nul
echo Built: %OUT%
