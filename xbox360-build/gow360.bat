@echo off
setlocal
chcp 65001 >nul
title God of War PSP para Xbox 360 (xsdk)

rem Uso: arraste a ISO (ou CHD) do UMD em cima deste .bat, ou rode e digite o caminho.
rem      gow360.bat <ISO> padrao (ou rapido, ou lto): escolhe o perfil sem perguntar
rem Faz tudo pelo WSL: instala o xsdk e a toolchain, recompila o jogo e gera o .xex.

set "HERE=%~dp0"
set "HERE=%HERE:~0,-1%"
set "DISC=%~1"
if "%DISC%"=="" (
	echo Arraste a ISO/CHD do UMD do God of War para esta janela e aperte Enter:
	set /p "DISC=> "
)
set "DISC=%DISC:"=%"
if not exist "%DISC%" (
	echo Arquivo nao encontrado: %DISC%
	pause
	exit /b 1
)

rem ---- perfil de compilacao -----------------------------------------------------------------
set "PERFIL=%~2"
if "%PERFIL%"=="" (
	echo.
	echo Perfil de compilacao:
	echo   1 = padrao  -O2, o build de sempre
	echo   2 = rapido  -O3 no runtime: renderizador, vertices, audio
	echo   3 = lto     rapido + otimizacao no link: mais lento para compilar, precisa de mais RAM
	choice /c 123 /n /t 10 /d 1 /m "Escolha 1, 2 ou 3 (10 s: padrao): "
	if errorlevel 3 (set "PERFIL=lto") else if errorlevel 2 (set "PERFIL=rapido") else (set "PERFIL=padrao")
)
echo Perfil: %PERFIL%

rem ---- WSL e uma distribuicao Linux -------------------------------------------------------
rem Usa a distribuicao padrao do WSL, qualquer que seja (Ubuntu, Debian...). Sem nenhuma (ou sem o
rem proprio WSL), instala o Debian: "wsl --install -d Debian" instala o WSL junto, se faltar.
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

rem ---- caminhos do Windows vistos pelo Linux ------------------------------------------------
for /f "usebackq delims=" %%p in (`wsl -- wslpath -a "%HERE%"`) do set "W_HERE=%%p"
for /f "usebackq delims=" %%p in (`wsl -- wslpath -a "%DISC%"`) do set "W_DISC=%%p"

rem ---- tudo o resto -------------------------------------------------------------------------
wsl -- bash "%W_HERE%/gow360_build.sh" "%W_DISC%" "%W_HERE%" "%PERFIL%"
if errorlevel 1 (
	echo.
	echo FALHOU. A mensagem de erro esta acima; rode de novo depois de corrigir: ele continua de onde parou.
	pause
	exit /b 1
)
if exist "%HERE%\saida_xbox360" explorer "%HERE%\saida_xbox360"
pause
