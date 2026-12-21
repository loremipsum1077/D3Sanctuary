@echo off
rem Builds the game server from your own NSDiablo3Decomp checkout. See docs/RELEASES.md.
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0tools\Build-GameServer.ps1" %*
set result=%errorlevel%
if "%~1"=="" pause
exit /b %result%
