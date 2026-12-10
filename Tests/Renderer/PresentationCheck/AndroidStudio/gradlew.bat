@echo off
setlocal
set "template=%~dp0..\..\..\..\Templates\Android"
call "%template%\gradlew.bat" -p "%template%" %*
exit /b %errorlevel%
