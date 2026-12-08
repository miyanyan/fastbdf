@echo off
if /i "%VSCMD_ARG_TGT_ARCH%"=="x64" exit /b 0
set "_cppkits_vswhere=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if exist "%_cppkits_vswhere%" (
    for /f "usebackq delims=" %%I in (`"%_cppkits_vswhere%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do (
        call "%%I\Common7\Tools\VsDevCmd.bat" -no_logo -arch=x64 -host_arch=x64 >nul
    )
)
set "_cppkits_vswhere="
