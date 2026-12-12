@echo off
setlocal
set "VCVARS=D:\Program Files (x86)\Microsoft Visual Studio\2019\BuildTools\VC\Auxiliary\Build\vcvars64.bat"
if not exist "%VCVARS%" exit /b 90
call "%VCVARS%" >nul 2>&1
if errorlevel 1 exit /b 91
set "ROOT=%~dp0.."
set "OUT=%ROOT%\build\webview-sponsor-test"
if not exist "%OUT%" mkdir "%OUT%"
pushd "%OUT%"
cl /nologo /EHsc /std:c++17 /W3 /permissive- /DUNICODE /D_UNICODE /DCD_WEBVIEW_SPONSOR_HARNESS /MT ^
   /I"%ROOT%\src" /Fe"webview_sponsor_harness.exe" ^
   "%ROOT%\tests\webview_sponsor_harness.cpp" "%ROOT%\src\sponsor.cpp" ^
   "%ROOT%\src\banner_host.cpp" "%ROOT%\src\online_banner.cpp" ^
   "%ROOT%\src\online_banner_machine.cpp" "%ROOT%\src\online_banner_client.cpp" ^
   "%ROOT%\src\theme.cpp" "%ROOT%\src\util.cpp" "%ROOT%\src\qr_magnifier.cpp" ^
   /link /SUBSYSTEM:CONSOLE user32.lib gdi32.lib shell32.lib comctl32.lib ole32.lib advapi32.lib ^
     shlwapi.lib winhttp.lib windowscodecs.lib bcrypt.lib msimg32.lib gdiplus.lib delayimp.lib /DELAYLOAD:gdiplus.dll
set "RC=%ERRORLEVEL%"
if "%RC%"=="0" (
   copy /y "%ROOT%\third_party\webview2\x64\WebView2Loader.dll" . >nul
   if errorlevel 1 (popd & exit /b 92)
   .\webview_sponsor_harness.exe
)
if "%RC%"=="0" set "RC=%ERRORLEVEL%"
popd
echo WEBVIEW_TEST_EXIT=%RC%
exit /b %RC%
