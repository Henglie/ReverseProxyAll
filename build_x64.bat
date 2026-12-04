@echo off
chcp 65001 >nul
setlocal
set "VS_VCVARS=C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat"
if not exist "%VS_VCVARS%" (
  for /f "usebackq tokens=*" %%i in (`"%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" -latest -products * -property installationPath`) do set "VS_VCVARS=%%i\VC\Auxiliary\Build\vcvars64.bat"
)
if not exist "%VS_VCVARS%" (
  echo [ERROR] vcvars64.bat not found.
  exit /b 1
)
call "%VS_VCVARS%" >nul
cd /d "%~dp0"
cmake --preset windows-release
if errorlevel 1 exit /b 1
cmake --build --preset release
if errorlevel 1 exit /b 1
echo [OK] Build succeeded: build\release\bin
endlocal
