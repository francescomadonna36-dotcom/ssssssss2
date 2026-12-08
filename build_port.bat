@echo off
setlocal
rem Build the ROB RUN overlay and its embedded menu resource.
rem Output: one RobRunPort.exe with menu and WebView2 loader linked in.
rem The installed WebView2 Runtime remains a system dependency.
cd /d "%~dp0"

set "VS="
for %%P in (
    "C:\Program Files (x86)\Microsoft Visual Studio\18\BuildTools"
    "C:\Users\Francesco\Desktop\nova\tools\VSBuildTools"
    "C:\Program Files\Microsoft Visual Studio\18\Community"
    "C:\Program Files\Microsoft Visual Studio\18\Professional"
    "C:\Program Files\Microsoft Visual Studio\2022\Community"
    "C:\Program Files\Microsoft Visual Studio\2022\Professional"
) do if not defined VS if exist "%%~P\VC\Auxiliary\Build\vcvars64.bat" set "VS=%%~P"
if not defined VS (
    echo [ERROR] vcvars64.bat not found - edit the VS detection above.
    pause
    exit /b 1
)
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul
if errorlevel 1 ( echo VCVARS_FAIL & exit /b 1 )

set "WV2=%~dp0WebView2SDK"
set "WV2_INCLUDE=%WV2%\include"
set "WV2_LIB=%WV2%\lib\x64"
if exist "%WV2%\build\native\include\WebView2.h" if exist "%WV2%\build\native\x64\WebView2LoaderStatic.lib" (
    set "WV2_INCLUDE=%WV2%\build\native\include"
    set "WV2_LIB=%WV2%\build\native\x64"
)
if not exist "%WV2_INCLUDE%\WebView2.h" (
    echo [ERROR] WebView2 SDK missing under "%WV2%"
    pause
    exit /b 1
)

set "CFLAGS=/nologo /O2 /D_CRT_SECURE_NO_WARNINGS /W3 /MT /DRR_HAS_NOCLIP_CFG"
set "CXXFLAGS=/nologo /O2 /D_CRT_SECURE_NO_WARNINGS /W3 /MT /EHsc /DRR_HAS_NOCLIP_CFG"

echo [1/9] rr_esp.c + weapon icons
cl %CFLAGS% /c rr_esp.c /Fo:rr_esp.obj || goto fail
cl %CFLAGS% /c rr_icon_decode.c /Fo:rr_icon_decode.obj || goto fail
cl %CFLAGS% /c rr_weapon_icons.c /Fo:rr_weapon_icons.obj || goto fail
echo [2/9] rr_game.c
cl %CFLAGS% /c rr_game.c /Fo:rr_game.obj || goto fail
cl %CFLAGS% /c rr_skin.c /Fo:rr_skin.obj || goto fail
cl %CFLAGS% /c skeleton_restore.c /Fo:skeleton_restore.obj || goto fail
echo [3/9] rr_mem.c
cl %CFLAGS% /c rr_mem.c /Fo:rr_mem.obj || goto fail
cl %CFLAGS% /c rr_diag.c /Fo:rr_diag.obj || goto fail
echo [4/9] rr_unity.c
cl %CFLAGS% /c rr_unity.c /Fo:rr_unity.obj || goto fail
echo [5/9] rr_chain.c
cl %CFLAGS% /c rr_chain.c /Fo:rr_chain.obj || goto fail
echo [6/9] rr_draw.c
cl %CFLAGS% /c rr_draw.c /Fo:rr_draw.obj || goto fail
cl %CFLAGS% /c rr_aim.c /Fo:rr_aim.obj || goto fail
cl %CFLAGS% /c rr_silent.c /Fo:rr_silent.obj || goto fail
cl %CFLAGS% /c rr_weapon.c /Fo:rr_weapon.obj || goto fail
cl %CFLAGS% /c rr_noclip.c /Fo:rr_noclip.obj || goto fail
cl %CXXFLAGS% /c rr_recoil_input.cpp /Fo:rr_recoil_input.obj || goto fail
cl %CFLAGS% /c rr_los_geom.c /Fo:rr_los_geom.obj || goto fail
cl %CFLAGS% /c rr_los_capture.c /Fo:rr_los_capture.obj || goto fail
cl %CFLAGS% /c rr_los_runtime.c /Fo:rr_los_runtime.obj || goto fail
cl %CFLAGS% /c rr_los.c /Fo:rr_los.obj || goto fail
echo [7/9] gpu.cpp + menu_webview.cpp
cl %CXXFLAGS% /c /I "%WV2_INCLUDE%" gpu.cpp /Fo:gpu.obj || goto fail
cl %CXXFLAGS% /c /I "%WV2_INCLUDE%" menu_webview.cpp /Fo:menu_webview.obj || goto fail
cl %CXXFLAGS% /c license_http.cpp /Fo:license_http.obj || goto fail
cl %CXXFLAGS% /c license_device.cpp /Fo:license_device.obj || goto fail
echo [8/9] rr_spawn.c rr_nodescan.c rr_classscan.c + rr_find.c
cl %CFLAGS% /c rr_spawn.c /Fo:rr_spawn.obj || goto fail
cl %CFLAGS% /c rr_nodescan.c /Fo:rr_nodescan.obj || goto fail
cl %CFLAGS% /c rr_classscan.c /Fo:rr_classscan.obj || goto fail
cl %CFLAGS% /c rr_find.c /Fo:rr_find.obj || goto fail
echo [9/9] resources + link
rc /nologo /fo app.res app.rc || goto fail
link /nologo /SUBSYSTEM:WINDOWS /MACHINE:X64 /OUT:RobRunPort.exe ^
  rr_esp.obj rr_icon_decode.obj rr_weapon_icons.obj rr_game.obj rr_skin.obj skeleton_restore.obj rr_mem.obj rr_diag.obj rr_unity.obj rr_chain.obj rr_draw.obj rr_aim.obj ^
  rr_silent.obj rr_weapon.obj rr_noclip.obj rr_recoil_input.obj ^
  rr_los_geom.obj rr_los_capture.obj rr_los_runtime.obj rr_los.obj rr_spawn.obj ^
 rr_nodescan.obj rr_classscan.obj rr_find.obj ^
  gpu.obj menu_webview.obj license_http.obj license_device.obj app.res ^
  kernel32.lib user32.lib gdi32.lib comctl32.lib advapi32.lib ole32.lib oleaut32.lib uuid.lib shell32.lib ^
  d3d11.lib dxgi.lib d2d1.lib dwrite.lib dcomp.lib d3dcompiler.lib dbghelp.lib winhttp.lib crypt32.lib bcrypt.lib ^
  /LIBPATH:"%WV2_LIB%" WebView2LoaderStatic.lib || goto fail

echo.
echo BUILD_OK  -^>  RobRunPort.exe
pause
exit /b 0

:fail
echo BUILD_FAIL
pause
exit /b 1
