@echo off
setlocal
cd /d "%~dp0"
where msbuild >nul 2>&1
if errorlevel 1 (
  echo Use the Visual Studio 2022 x64 Native Tools Command Prompt.
  exit /b 1
)
msbuild USB_Client_Server_MFC.sln /m /t:Build /p:Configuration=Release /p:Platform=x64
if errorlevel 1 exit /b 1
if not exist bin\Release\USB_Client.exe exit /b 1
if not exist bin\Release\USB_Server.exe exit /b 1
echo Build OK - bin\Release
