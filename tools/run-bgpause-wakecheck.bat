@echo off
rem Builds and runs tools\probe\bgpause_wakecheck.cpp: the real engine and suspender against three
rem dummy games, with the foreground and the keys faked. About 80 s. It never takes the desktop's
rem focus, so it can run while the PC is in use (Gate B and cd_tests cannot).
rem   run-bgpause-wakecheck.bat [other engine.cpp]    the argument checks an older engine
setlocal
set "VCVARS=D:\Program Files (x86)\Microsoft Visual Studio\2019\BuildTools\VC\Auxiliary\Build\vcvars64.bat"
if not exist "%VCVARS%" exit /b 90
call "%VCVARS%" >nul 2>&1
if errorlevel 1 exit /b 91
for %%I in ("%~dp0..") do set "ROOT=%%~fI"
set "OUT=%ROOT%\build\wakecheck"
set "ENGINE=%ROOT%\src\engine.cpp"
if not "%~1"=="" set "ENGINE=%~f1"
if not exist "%OUT%\obj" mkdir "%OUT%\obj"
pushd "%OUT%"
set "FLAGS=/nologo /EHsc /Od /std:c++17 /W3 /wd4566 /permissive- /DUNICODE /D_UNICODE /MT"
cl %FLAGS% /I"%ROOT%\src" /Fo"obj\\" /Fe"wake_game.exe" "%ROOT%\tools\probe\bgpause_dummy.cpp" ^
   /link /SUBSYSTEM:WINDOWS user32.lib shell32.lib
if errorlevel 1 (popd & exit /b 92)
copy /y wake_game.exe wake_front.exe >nul
copy /y wake_game.exe wake_slow.exe >nul
rem CD_WEBVIEW_SPONSOR_HARNESS keeps the log out of the user's %%LOCALAPPDATA%% (util.cpp).
cl %FLAGS% /DCD_TESTS /DCD_WEBVIEW_SPONSOR_HARNESS /I"%ROOT%\src" /Fo"obj\\" /Fe"wakecheck.exe" ^
   "%ROOT%\tools\probe\bgpause_wakecheck.cpp" "%ENGINE%" "%ROOT%\src\applier.cpp" ^
   "%ROOT%\src\util.cpp" "%ROOT%\src\topology.cpp" "%ROOT%\src\config.cpp" ^
   "%ROOT%\src\procwatch.cpp" "%ROOT%\src\suspender.cpp" "%ROOT%\src\dpc_monitor.cpp" ^
   "%ROOT%\src\games.cpp" /link /SUBSYSTEM:CONSOLE user32.lib advapi32.lib shell32.lib ^
   shlwapi.lib psapi.lib ole32.lib
if errorlevel 1 (popd & exit /b 93)
.\wakecheck.exe "%OUT%"
set "RC=%ERRORLEVEL%"
popd
echo WAKECHECK_EXIT=%RC%
exit /b %RC%
