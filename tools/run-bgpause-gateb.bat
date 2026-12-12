@echo off
setlocal
set "ROOT=%~dp0.."
"%ROOT%\build\bgpause_gateb.exe" "%ROOT%\build\bgpause_dummy.exe"
set "RC=%ERRORLEVEL%"
rem HARNESS_EXIT 0: all PASS. 1: a FAIL. 3: a SKIP and no FAIL (not a pass). 2: the harness could not
rem start (temp folder, Ctrl+C handler, dummy copies); a scenario's own setup failure is a FAIL (1).
echo HARNESS_EXIT=%RC%
exit /b %RC%
