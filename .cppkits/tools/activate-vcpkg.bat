@echo off
if not defined VCPKG_ROOT if exist "%PIXI_PROJECT_ROOT%\vcpkg.json" set "VCPKG_ROOT=%PIXI_PROJECT_ROOT%\.tools\vcpkg"
