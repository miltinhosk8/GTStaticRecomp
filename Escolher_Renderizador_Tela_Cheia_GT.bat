@echo off
setlocal
cd /d "%~dp0"
title Gran Turismo - Configuracao Inicial
:renderer
cls
echo ===========================================
echo      GRAN TURISMO - CONFIGURACAO INICIAL
echo ===========================================
echo.
echo   RENDERIZADOR
echo   1 - Automatico (SDL)
echo   2 - DirectX 11 (SDL)
echo   3 - DirectX 9 (SDL)
echo   4 - DirectX 12 (ainda nao implementado)
echo   5 - Vulkan (ainda nao implementado)
echo.
choice /c 12345 /n /m "Escolha o renderizador [1-5]: "
set "opt=%errorlevel%"
if "%opt%"=="4" goto unsupported
if "%opt%"=="5" goto unsupported
set "api=auto"
if "%opt%"=="2" set "api=dx11"
if "%opt%"=="3" set "api=dx9"
:screen
cls
echo ===========================================
echo        MODO DE EXIBICAO
 echo ===========================================
echo.
echo   1 - Tela cheia (sem bordas)
echo   2 - Janela
 echo.
choice /c 12 /n /m "Escolha o modo [1-2]: "
set "screenopt=%errorlevel%"
set "screenarg=--windowed"
if "%screenopt%"=="1" set "screenarg=--fullscreen"
if not exist "gt.exe" (
 echo.
 echo ERRO: gt.exe nao encontrado nesta pasta.
 pause
 exit /b 1
)
echo.
echo Iniciando Gran Turismo: %api% %screenarg%
start "" "%~dp0gt.exe" --renderer %api% %screenarg%
exit /b 0
:unsupported
echo.
echo Esta API ainda precisa de um backend grafico proprio.
echo Selecione Automatico, DirectX 11 ou DirectX 9.
pause
goto renderer
