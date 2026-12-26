@echo off
setlocal
cd /d "%~dp0"

if /i "%~1"=="--check" (
    echo ============================================================
    echo  High-Performance EOTF Boost Suite - Single-Source Drift Check
    echo ============================================================
    echo.
    powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0build_shaders.ps1" -Check
    if errorlevel 1 (
        echo [ERROR] Drift or shader verification failed.
        if /i not "%~2"=="--no-pause" pause
        exit /b 1
    )
    echo.
    echo [PASS] All shared cores, .fx shaders, and SM6.0/SM5.0 headers are in sync.
    if /i not "%~2"=="--no-pause" pause
    exit /b 0
)

echo ============================================================
echo  High-Performance EOTF Boost Suite - Unified Visual Studio Build
echo  1. shaders\EOTF_Boost_FO32U2P_F06_v3.fx
echo  2. shaders\GlareBloom.fx
echo  3. output\WuWa_GlareBloom_EOTF.addon64       ^(Unified EOTF Boost + WuWa Glare^)
echo  4. output\FO32U2P_EOTF_PreFG.addon64         ^(Standalone EOTF Boost - Experimental^)
echo  5. output\WuWa_GlareBloom.addon64            ^(WuWa GlareBloom Bonus Only^)
echo ============================================================
echo.

REM 1. Locate Visual Studio via vswhere (with direct filesystem fallback)
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
set "VS_PATH="
if exist "%VSWHERE%" (
    for /f "usebackq tokens=*" %%i in (`"%VSWHERE%" -latest -prerelease -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do (
        set "VS_PATH=%%i"
    )
)

if "%VS_PATH%"=="" (
    for /f "usebackq tokens=*" %%i in (`powershell -NoProfile -Command "$items = @(Get-Item -Path (Join-Path $env:ProgramFiles 'Microsoft Visual Studio\*\*\VC\Auxiliary\Build\vcvars64.bat'), (Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\*\*\VC\Auxiliary\Build\vcvars64.bat') -ErrorAction SilentlyContinue); if ($items.Count -gt 0) { $best = ($items | Sort-Object FullName -Descending)[0]; Split-Path (Split-Path (Split-Path (Split-Path $best.FullName -Parent) -Parent) -Parent) -Parent }"`) do (
        set "VS_PATH=%%i"
    )
)

if "%VS_PATH%"=="" (
    echo [ERROR] Visual Studio C++ x64 build tools not found.
    if /i not "%~1"=="--no-pause" pause
    exit /b 1
)

echo [1/6] Initializing Visual Studio x64 environment...
call "%VS_PATH%\VC\Auxiliary\Build\vcvars64.bat" >nul 2>&1
if errorlevel 1 (
    echo [ERROR] Failed to initialize vcvars64.bat.
    if /i not "%~1"=="--no-pause" pause
    exit /b 1
)

REM 2. Sync .fx shaders & compile signed DXIL/DXBC headers
echo [2/6] Syncing shared HLSL cores ^& compiling DXIL/DXBC headers...
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0build_shaders.ps1"
if errorlevel 1 (
    echo [ERROR] Failed to sync/compile shaders with Windows SDK tools.
    if /i not "%~1"=="--no-pause" pause
    exit /b 1
)

REM 3. Locate cached ReShade v6.8.0 (API v20) + Dear ImGui v1.92.5-docking (19250) headers
set "RESHADE_DIR=third_party\reshade-6.8.0"
set "IMGUI_DIR=third_party\imgui-1.92.5-docking"

if not exist "%RESHADE_DIR%\include\reshade.hpp" if not exist "third_party" mkdir "third_party"

if not exist "%RESHADE_DIR%\include\reshade.hpp" (
    echo [3/6] Downloading ReShade v6.8.0 ^(API v20^) headers...
    powershell -NoProfile -Command "Invoke-WebRequest -Uri 'https://github.com/crosire/reshade/archive/refs/tags/v6.8.0.zip' -OutFile 'third_party\reshade.zip'; Expand-Archive -Path 'third_party\reshade.zip' -DestinationPath 'third_party' -Force; Remove-Item 'third_party\reshade.zip'"
    if not exist "%RESHADE_DIR%\include\reshade.hpp" (
        echo [ERROR] Failed to download ReShade v6.8.0 headers.
        if /i not "%~1"=="--no-pause" pause
        exit /b 1
    )
) else (
    echo [3/6] Using cached ReShade v6.8.0 ^(API v20^) headers...
)

if not exist "%IMGUI_DIR%\imgui.h" (
    echo       Downloading Dear ImGui v1.92.5-docking ^(19250^) headers...
    powershell -NoProfile -Command "Invoke-WebRequest -Uri 'https://github.com/ocornut/imgui/archive/refs/tags/v1.92.5-docking.zip' -OutFile 'third_party\imgui.zip'; Expand-Archive -Path 'third_party\imgui.zip' -DestinationPath 'third_party' -Force; Remove-Item 'third_party\imgui.zip'"
    if not exist "%IMGUI_DIR%\imgui.h" (
        echo [ERROR] Failed to download Dear ImGui v1.92.5-docking headers.
        if /i not "%~1"=="--no-pause" pause
        exit /b 1
    )
)

REM 4. Compile WuWa_GlareBloom.addon64 (WUWA_INCLUDE_EOTF=0)
if not exist "output" mkdir "output"
del /q "output\.tmp_addon_glare.obj" "output\.tmp_WuWa_GlareBloom.*" 2>nul

echo [4/6] Compiling output\WuWa_GlareBloom.addon64 ^(WUWA_INCLUDE_EOTF=0^)...
cl.exe /nologo /LD /O2 /W4 /WX /EHsc /std:c++20 /utf-8 /MT /Brepro /DWIN32_LEAN_AND_MEAN /DNOMINMAX ^
    /DIMGUI_DISABLE_OBSOLETE_FUNCTIONS /DImTextureID=ImU64 /DWUWA_INCLUDE_EOTF=0 ^
    /I"%RESHADE_DIR%\include" /I"%IMGUI_DIR%" /I"addons\eotf_boost_wuwa_unified" /I"shared" ^
    "addons\eotf_boost_wuwa_unified\addon_main.cpp" ^
    /Fo:"output\.tmp_addon_glare.obj" ^
    /Fe:"output\.tmp_WuWa_GlareBloom.addon64" ^
    /link /DEBUG:NONE /BREPRO /IMPLIB:"output\.tmp_WuWa_GlareBloom.lib" user32.lib

if errorlevel 1 (
    del /q "output\.tmp_addon_glare.obj" "output\.tmp_WuWa_GlareBloom.*" 2>nul
    echo [ERROR] Compilation of WuWa_GlareBloom.addon64 failed.
    if /i not "%~1"=="--no-pause" pause
    exit /b 1
)
move /Y "output\.tmp_WuWa_GlareBloom.addon64" "output\WuWa_GlareBloom.addon64" >nul
if errorlevel 1 (
    del /q "output\.tmp_addon_glare.obj" "output\.tmp_WuWa_GlareBloom.*" 2>nul
    echo [ERROR] Atomic move of output\WuWa_GlareBloom.addon64 failed.
    if /i not "%~1"=="--no-pause" pause
    exit /b 1
)
del /q "output\.tmp_addon_glare.obj" "output\.tmp_WuWa_GlareBloom.lib" "output\.tmp_WuWa_GlareBloom.exp" 2>nul

REM 5. Compile WuWa_GlareBloom_EOTF.addon64 (WUWA_INCLUDE_EOTF=1)
del /q "output\.tmp_addon_eotf.obj" "output\.tmp_WuWa_GlareBloom_EOTF.*" 2>nul

echo [5/6] Compiling output\WuWa_GlareBloom_EOTF.addon64 ^(WUWA_INCLUDE_EOTF=1^)...
cl.exe /nologo /LD /O2 /W4 /WX /EHsc /std:c++20 /utf-8 /MT /Brepro /DWIN32_LEAN_AND_MEAN /DNOMINMAX ^
    /DIMGUI_DISABLE_OBSOLETE_FUNCTIONS /DImTextureID=ImU64 /DWUWA_INCLUDE_EOTF=1 ^
    /I"%RESHADE_DIR%\include" /I"%IMGUI_DIR%" /I"addons\eotf_boost_wuwa_unified" /I"shared" ^
    "addons\eotf_boost_wuwa_unified\addon_main.cpp" ^
    /Fo:"output\.tmp_addon_eotf.obj" ^
    /Fe:"output\.tmp_WuWa_GlareBloom_EOTF.addon64" ^
    /link /DEBUG:NONE /BREPRO /IMPLIB:"output\.tmp_WuWa_GlareBloom_EOTF.lib" user32.lib

if errorlevel 1 (
    del /q "output\.tmp_addon_eotf.obj" "output\.tmp_WuWa_GlareBloom_EOTF.*" 2>nul
    echo [ERROR] Compilation of WuWa_GlareBloom_EOTF.addon64 failed.
    if /i not "%~1"=="--no-pause" pause
    exit /b 1
)
move /Y "output\.tmp_WuWa_GlareBloom_EOTF.addon64" "output\WuWa_GlareBloom_EOTF.addon64" >nul
if errorlevel 1 (
    del /q "output\.tmp_addon_eotf.obj" "output\.tmp_WuWa_GlareBloom_EOTF.*" 2>nul
    echo [ERROR] Atomic move of output\WuWa_GlareBloom_EOTF.addon64 failed.
    if /i not "%~1"=="--no-pause" pause
    exit /b 1
)
del /q "output\.tmp_addon_eotf.obj" "output\.tmp_WuWa_GlareBloom_EOTF.lib" "output\.tmp_WuWa_GlareBloom_EOTF.exp" 2>nul

REM 6. Compile FO32U2P_EOTF_PreFG.addon64 (Experimental Standalone Universal)
del /q "output\.tmp_addon_prefg.obj" "output\.tmp_FO32U2P_EOTF_PreFG.*" 2>nul

echo [6/6] Compiling output\FO32U2P_EOTF_PreFG.addon64 ^(Experimental Standalone^)...
cl.exe /nologo /LD /O2 /W4 /WX /EHsc /std:c++20 /utf-8 /MT /Brepro /DWIN32_LEAN_AND_MEAN /DNOMINMAX ^
    /DIMGUI_DISABLE_OBSOLETE_FUNCTIONS /DImTextureID=ImU64 ^
    /I"%RESHADE_DIR%\include" /I"%IMGUI_DIR%" /I"addons\eotf_boost_standalone_experimental" /I"shared" ^
    "addons\eotf_boost_standalone_experimental\addon_main.cpp" ^
    /Fo:"output\.tmp_addon_prefg.obj" ^
    /Fe:"output\.tmp_FO32U2P_EOTF_PreFG.addon64" ^
    /link /DEBUG:NONE /BREPRO /IMPLIB:"output\.tmp_FO32U2P_EOTF_PreFG.lib" d3d11.lib dxgi.lib user32.lib

if errorlevel 1 (
    del /q "output\.tmp_addon_prefg.obj" "output\.tmp_FO32U2P_EOTF_PreFG.*" 2>nul
    echo [ERROR] Compilation of FO32U2P_EOTF_PreFG.addon64 failed.
    if /i not "%~1"=="--no-pause" pause
    exit /b 1
)
move /Y "output\.tmp_FO32U2P_EOTF_PreFG.addon64" "output\FO32U2P_EOTF_PreFG.addon64" >nul
if errorlevel 1 (
    del /q "output\.tmp_addon_prefg.obj" "output\.tmp_FO32U2P_EOTF_PreFG.*" 2>nul
    echo [ERROR] Atomic move of output\FO32U2P_EOTF_PreFG.addon64 failed.
    if /i not "%~1"=="--no-pause" pause
    exit /b 1
)
del /q "output\.tmp_addon_prefg.obj" "output\.tmp_FO32U2P_EOTF_PreFG.lib" "output\.tmp_FO32U2P_EOTF_PreFG.exp" 2>nul

echo.
echo ============================================================
echo  SUCCESS! Synchronized deliverables built:
echo    - shaders\EOTF_Boost_FO32U2P_F06_v3.fx
echo    - shaders\GlareBloom.fx
echo    - output\WuWa_GlareBloom.addon64
echo    - output\WuWa_GlareBloom_EOTF.addon64
echo    - output\FO32U2P_EOTF_PreFG.addon64 ^(Experimental^)
echo  WARNING: Review README.md anti-cheat notice before copying
echo  into any game directory.
echo ============================================================
if /i not "%~1"=="--no-pause" pause
