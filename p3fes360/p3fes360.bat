@echo off
setlocal
chcp 65001 >nul
title Persona 3 FES - PS2 para Xbox 360

rem Arraste a sua .iso (SLUS-21621, USA) em cima deste arquivo, ou abra e digite o caminho.
rem Tudo roda no WSL: confere e extrai o disco, compila o jogo e gera a pasta saida_xbox360.

set "HERE=%~dp0"
set "HERE=%HERE:~0,-1%"
set "DISC=%~1"
if not defined DISC (
	echo Arraste a .iso do Persona 3 FES, versao USA, para esta janela e aperte Enter:
	set /p "DISC=> "
)
if not defined DISC goto nofile
set "DISC=%DISC:"=%"
if not exist "%DISC%" goto nofile

wsl -e true >nul 2>&1
if errorlevel 1 (
	echo Instalando o Debian no WSL.
	echo - Se pedir para reiniciar o PC: reinicie e rode este .bat de novo.
	echo - Se pedir usuario e senha: crie, digite "exit" e rode este .bat de novo.
	wsl --install -d Debian
	pause
	exit /b 1
)

for /f "usebackq delims=" %%p in (`wsl -e wslpath -a "%HERE%"`) do set "W_HERE=%%p"
for /f "usebackq delims=" %%p in (`wsl -e wslpath -a "%DISC%"`) do set "W_DISC=%%p"

wsl -e bash "%W_HERE%/tools/build_all.sh" "%W_DISC%" "%W_HERE%/saida_xbox360"
if errorlevel 1 (
	echo.
	echo FALHOU. O motivo esta acima. Rode de novo depois de corrigir: ele continua de onde parou.
	pause
	exit /b 1
)
explorer "%HERE%\saida_xbox360"
pause
exit /b 0

:nofile
echo Arquivo nao encontrado: %DISC%
pause
exit /b 1
