@echo off
setlocal
rem UNIFIED build entry (slimming step 1): default build produces the single official
rem root artifact Gp8HandM25.dll; "build.bat test" produces Gp8HandM25-test.dll.
rem M2 write-capable handler build. /MD (dynamic CRT) is intentional: Qt5Core.dll and
rem GPCore.dll both depend on MSVCP140.dll / VCRUNTIME140.dll, so using the same
rem shared CRT keeps new/delete and std::string ABI consistent across modules.
set "ROOT=%~dp0"
set "VCVARS=%GP8_VCVARS%"
if "%VCVARS%"=="" (
  set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
  if exist "%VSWHERE%" (
    for /f "usebackq delims=" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do (
      if exist "%%i\VC\Auxiliary\Build\vcvars64.bat" set "VCVARS=%%i\VC\Auxiliary\Build\vcvars64.bat"
    )
  )
)
if "%VCVARS%"=="" (echo [ERR] set GP8_VCVARS to vcvars64.bat or install VS2022 Build Tools & exit /b 1)
if not exist "%VCVARS%" (echo [ERR] missing VCVARS: %VCVARS% & exit /b 1)
set "QTBASE=%GP8_QTBASE%"
if "%QTBASE%"=="" (echo [ERR] set GP8_QTBASE to Qt 5.15.3 qtbase source directory & exit /b 1)
if not exist "%QTBASE%\include\QtCore" (echo [ERR] missing Qt headers under %QTBASE%\include\QtCore & exit /b 1)
if not exist "%ROOT%work\Qt5Core.lib" (echo [ERR] missing import libs in %ROOT%work & exit /b 1)
call "%VCVARS%" || exit /b 1
set "MODE=%~1"
if "%MODE%"=="test" (
  set "DEFS=/DGP8M25_TEST_ONLY"
  set "OUTDLL=%ROOT%Gp8HandM25-test.dll"
  set "OUTOBJ=%ROOT%work\Gp8HandM25-test.obj"
) else (
  set "DEFS="
  set "OUTDLL=%ROOT%Gp8HandM25.dll"
  set "OUTOBJ=%ROOT%work\Gp8HandM25.obj"
)
cl /nologo /std:c++17 /O2 /MD /EHsc /LD /DNDEBUG /DQT_NO_DEBUG /DUNICODE /D_UNICODE /utf-8 %DEFS% ^
  /I "%QTBASE%\include" /I "%QTBASE%\include\QtCore" /I "%QTBASE%\include\QtGui" /I "%QTBASE%\include\QtWidgets" ^
  /Fe:"%OUTDLL%" /Fo:"%OUTOBJ%" ^
  "%ROOT%src\Gp8HandM25.cpp" ^
  "%ROOT%work\Qt5Core.lib" "%ROOT%work\Qt5Gui.lib" "%ROOT%work\Qt5Widgets.lib" ^
  /link /SUBSYSTEM:WINDOWS /MACHINE:X64 /NOLOGO kernel32.lib user32.lib
if errorlevel 1 (echo [ERR] compile failed & exit /b 1)
echo BUILD OK: %OUTDLL%
