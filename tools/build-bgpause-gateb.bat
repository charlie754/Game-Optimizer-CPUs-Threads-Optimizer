@echo off
REM Gate B background-game-pause build: dummy GUI and console harness.
setlocal enabledelayedexpansion
set "VCVARS=D:\Program Files (x86)\Microsoft Visual Studio\2019\BuildTools\VC\Auxiliary\Build\vcvars64.bat"
if not exist "%VCVARS%" ( echo ERROR: vcvars64.bat not found & exit /b 90 )
call "%VCVARS%" >nul 2>&1
if errorlevel 1 ( echo ERROR: vcvars64 failed & exit /b 91 )
set "ROOT=%~dp0.."
if not exist "%ROOT%\build" mkdir "%ROOT%\build"
if not exist "%ROOT%\build\objbgp" mkdir "%ROOT%\build\objbgp"
set "RC=0"
pushd "%ROOT%\build"
cl /nologo /EHsc /Od /Zi /std:c++17 /W3 /permissive- /DUNICODE /D_UNICODE /MT ^
   /I"%ROOT%\src" /Fo"objbgp\\" /Fe"bgpause_dummy.exe" ^
   "%ROOT%\tools\probe\bgpause_dummy.cpp" ^
   /link /SUBSYSTEM:WINDOWS user32.lib shell32.lib
if errorlevel 1 set "RC=1"
cl /nologo /EHsc /Od /Zi /std:c++17 /W3 /permissive- /DUNICODE /D_UNICODE /DCD_TESTS /MT ^
   /I"%ROOT%\src" /Fo"objbgp\\" /Fe"bgpause_gateb.exe" ^
   "%ROOT%\tools\probe\bgpause_gateb.cpp" ^
   "%ROOT%\src\applier.cpp" "%ROOT%\src\util.cpp" "%ROOT%\src\topology.cpp" ^
   "%ROOT%\src\config.cpp" "%ROOT%\src\procwatch.cpp" "%ROOT%\src\engine.cpp" ^
   "%ROOT%\src\suspender.cpp" "%ROOT%\src\dpc_monitor.cpp" "%ROOT%\src\games.cpp" ^
   /link /SUBSYSTEM:CONSOLE user32.lib advapi32.lib shell32.lib shlwapi.lib psapi.lib ole32.lib
if errorlevel 1 set "RC=1"
popd
echo BUILD_EXIT=%RC%
exit /b %RC%
