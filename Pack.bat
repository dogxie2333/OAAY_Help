@echo off
setlocal

set "ROOT=%~dp0"
set "BUILD_DIR=%ROOT%cmake-build-debug"
if not "%~1"=="" set "BUILD_DIR=%~1"
set "PACK_DIR=%ROOT%Pack"

if not exist "%BUILD_DIR%\OAAY_Help.exe" (
    echo [ERROR] OAAY_Help.exe not found in: "%BUILD_DIR%"
    echo Build the project first, or pass the build folder as argument.
    echo Example: Pack.bat "D:\JetBrainsProjects\Clion_Projects\OAAY_Help\cmake-build-debug"
    exit /b 1
)

if exist "%PACK_DIR%" rmdir /s /q "%PACK_DIR%"
mkdir "%PACK_DIR%"

echo [INFO] Source: "%BUILD_DIR%"
echo [INFO] Target: "%PACK_DIR%"

copy /y "%BUILD_DIR%\OAAY_Help.exe" "%PACK_DIR%\" >nul

set "WINDEPLOYQT="
for /f "delims=" %%I in ('where windeployqt 2^>nul') do (
    set "WINDEPLOYQT=%%I"
    goto :found_windeployqt
)

if exist "%BUILD_DIR%\CMakeCache.txt" (
    for /f "tokens=1,* delims==" %%A in ('findstr /b "CMAKE_PREFIX_PATH:PATH=" "%BUILD_DIR%\CMakeCache.txt"') do (
        set "QT_PREFIX=%%B"
    )
    if defined QT_PREFIX (
        if exist "%QT_PREFIX%\bin\windeployqt.exe" (
            set "WINDEPLOYQT=%QT_PREFIX%\bin\windeployqt.exe"
        )
    )
)

if not defined WINDEPLOYQT (
    if exist "D:\QT\qtins\6.10.2\mingw_64\bin\windeployqt.exe" (
        set "WINDEPLOYQT=D:\QT\qtins\6.10.2\mingw_64\bin\windeployqt.exe"
    )
)

:found_windeployqt
if defined WINDEPLOYQT (
    echo [INFO] Using windeployqt: "%WINDEPLOYQT%"
    call "%WINDEPLOYQT%" --release --no-translations --no-system-d3d-compiler --no-opengl-sw "%PACK_DIR%\OAAY_Help.exe"
    if errorlevel 1 (
        echo [WARN] windeployqt failed, fallback to manual Qt copy...
    ) else (
        goto :copy_configs
    )
) else (
    echo [WARN] windeployqt not found in PATH, fallback to manual Qt copy...
)

for %%F in ("%BUILD_DIR%\Qt6Core.dll" "%BUILD_DIR%\Qt6Gui.dll" "%BUILD_DIR%\Qt6Widgets.dll" "%BUILD_DIR%\Qt6Network.dll" "%BUILD_DIR%\libgcc_s_seh-1.dll" "%BUILD_DIR%\libstdc++-6.dll" "%BUILD_DIR%\libwinpthread-1.dll") do (
    if exist "%%~fF" copy /y "%%~fF" "%PACK_DIR%\" >nul
)

if exist "%BUILD_DIR%\plugins" xcopy /e /i /y "%BUILD_DIR%\plugins" "%PACK_DIR%\plugins\" >nul

:copy_configs
for %%F in ("%BUILD_DIR%\param_history.json" "%BUILD_DIR%\command_history.json" "%BUILD_DIR%\ssh_config.json") do (
    if exist "%%~fF" copy /y "%%~fF" "%PACK_DIR%\" >nul
)

if exist "%ROOT%ICON" xcopy /e /i /y "%ROOT%ICON" "%PACK_DIR%\ICON\" >nul

echo [OK] Package created: "%PACK_DIR%"
exit /b 0
