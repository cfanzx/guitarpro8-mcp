@echo off
rem Compatibility shim: the unified build entry is build.bat and now produces Gp8HandM25.dll
call "%~dp0build.bat" %*
exit /b %ERRORLEVEL%

