@echo off
setlocal
chcp 65001 >nul
title Pokemon Emerald 3D para Xbox 360

rem Uso: arraste o .gba (ou .zip) do Pokemon Emerald americano em cima deste .bat.
rem A pasta pronta para o console sai em saida_emerald360, ao lado dele.

set "HERE=%~dp0"
set "HERE=%HERE:~0,-1%"
set "ROM=%~1"
if "%ROM%"=="" (
	echo Arraste o arquivo .gba do Pokemon Emerald para esta janela e aperte Enter:
	set /p "ROM=> "
)
set "ROM=%ROM:"=%"
if not exist "%ROM%" (
	echo Arquivo nao encontrado: %ROM%
	pause
	exit /b 1
)

rem ---- WSL e uma distribuicao Linux -------------------------------------------------------
wsl -e true >nul 2>&1
if errorlevel 1 (
	echo Instalando o Debian no WSL.
	echo - Se pedir para reiniciar o PC: reinicie e rode este .bat de novo.
	echo - Se abrir o Debian pedindo usuario e senha: crie, digite "exit" e rode este .bat de novo.
	echo.
	wsl --install -d Debian
	if errorlevel 1 (
		echo.
		echo A instalacao falhou. Abra a Microsoft Store, instale "Debian" ou "Ubuntu",
		echo abra uma vez para criar o usuario e rode este .bat de novo.
	)
	pause
	exit /b 1
)

for /f "usebackq delims=" %%p in (`wsl -- wslpath -a "%HERE%"`) do set "W_HERE=%%p"
for /f "usebackq delims=" %%p in (`wsl -- wslpath -a "%ROM%"`) do set "W_ROM=%%p"

wsl -- bash "%W_HERE%/emerald360_build.sh" "%W_ROM%" "%W_HERE%"
if errorlevel 1 (
	echo.
	echo FALHOU. A mensagem de erro esta acima; rode de novo depois de corrigir: ele continua de onde parou.
	pause
	exit /b 1
)
if exist "%HERE%\saida_emerald360" explorer "%HERE%\saida_emerald360"
pause
