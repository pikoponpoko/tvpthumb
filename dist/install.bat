@echo off
setlocal
rem TVPthumb: thumbnails and the preview pane for TVPaint .tvpp files (Explorer, XYplorer). Per user, no admin.
rem   install.bat      install or update (older versions are unregistered and removed)
rem   install.bat /u   uninstall
set "VER=1.2.1"
set "SRC=%~dp0"
set "BASE=%LOCALAPPDATA%\tvpthumb"
set "DST=%BASE%\%VER%"
set "R64=%SystemRoot%\System32\regsvr32.exe"
set "R32=%SystemRoot%\SysWOW64\regsvr32.exe"
rem double-click (Explorer starts it as "<full path>"): keep the window open at the end
set "DBL="
if /i [%0]==["%~f0"] set "DBL=1"
set "RC=0"
if /i "%~1"=="/u" goto uninstall

if not exist "%SRC%tvpthumb_x64.dll" goto missing
if not exist "%SRC%tvpthumb_x86.dll" goto missing
call :others :unreg
if not exist "%DST%" mkdir "%DST%"
del /f /q "%DST%\*.old" >nul 2>&1
call :put tvpthumb_x64.dll
if errorlevel 1 goto copyfail
call :put tvpthumb_x86.dll
if errorlevel 1 goto copyfail
rem 32-bit first, 64-bit last (Explorer is 64-bit)
if not exist "%R32%" goto reg64
"%R32%" /s "%DST%\tvpthumb_x86.dll"
if errorlevel 1 goto regfail
:reg64
"%R64%" /s "%DST%\tvpthumb_x64.dll"
if errorlevel 1 goto regfail
call :others :remove
echo TVPthumb %VER% installed: "%DST%"
goto done

:missing
echo tvpthumb_x64.dll and tvpthumb_x86.dll must be next to this file.
set "RC=1"
goto done
:copyfail
echo Could not copy the DLLs to "%DST%".
set "RC=1"
goto done
:regfail
echo regsvr32 failed.
set "RC=1"
goto done

:uninstall
set "VER="
call :others :unreg
cd /d "%TEMP%"
rd /s /q "%BASE%" 2>nul
if exist "%BASE%" echo Unregistered. Files still in use stay in "%BASE%".
if not exist "%BASE%" echo TVPthumb uninstalled.
goto done

:done
if defined DBL timeout /t 30
exit /b %RC%

rem call :put NAME  copies NAME into %DST% and compares it. A DLL in use (loaded by Explorer) is renamed aside first.
:put
if exist "%DST%\%~1" del /f /q "%DST%\%~1" >nul 2>&1
if exist "%DST%\%~1" move /y "%DST%\%~1" "%DST%\%~1.%RANDOM%.old" >nul 2>&1
copy /y "%SRC%%~1" "%DST%\%~1" >nul 2>&1
fc /b "%SRC%%~1" "%DST%\%~1" >nul 2>&1
exit /b %errorlevel%

rem call :others :label  runs :label "<folder>" for each version folder except %VER%
:others
if not exist "%BASE%" exit /b 0
pushd "%BASE%"
for /d %%D in (*) do if /i not "%%~nxD"=="%VER%" call %1 "%%~fD"
popd
exit /b 0

:remove
rd /s /q "%~1" 2>nul
exit /b 0

:unreg
if exist "%~1\tvpthumb_x64.dll" "%R64%" /s /u "%~1\tvpthumb_x64.dll"
if not exist "%R32%" exit /b 0
if exist "%~1\tvpthumb_x86.dll" "%R32%" /s /u "%~1\tvpthumb_x86.dll"
exit /b 0
