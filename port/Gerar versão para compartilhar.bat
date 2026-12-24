@echo off
rem Knights of Britannia: builds the package to share, with no game files, with a double click.
rem The work is done by packaging\windows\package_kob_publico.sh; the log goes to out\gerar-publico.log.
setlocal
cd /d "%~dp0"
title Gerar versao para compartilhar - Knights of Britannia Everton1989
if not defined MSYS2_ROOT set "MSYS2_ROOT=C:\MSYS2"
if not exist "%MSYS2_ROOT%\usr\bin\bash.exe" goto nomsys
chcp 65001 >nul
set "MSYSTEM=CLANG64"
set "CHERE_INVOKING=1"
"%MSYS2_ROOT%\usr\bin\bash.exe" -l packaging/windows/package_kob_publico.sh
set "RESULT=%ERRORLEVEL%"
echo.
pause
exit /b %RESULT%

:nomsys
if not exist out mkdir out
echo MSYS2 nao encontrado em %MSYS2_ROOT%. Para gerar a versao, instale o MSYS2
echo (https://www.msys2.org).
echo.
echo MSYS2 not found in %MSYS2_ROOT%. Install MSYS2.
pause
exit /b 1
