@echo off
setlocal
 title Gran Turismo - GTStaticRecomp
cd /d "F:\PASTA PRINCIPAL\Jogos\Emuladores\recompilados\gran turismo\GTStaticRecomp"
if errorlevel 1 (
 echo ERRO: Nao foi possivel acessar a pasta do jogo.
 pause
 exit /b 1
)
if not exist "Iniciar_GT.ps1" (
 echo ERRO: Iniciar_GT.ps1 nao encontrado nesta pasta.
 pause
 exit /b 1
)
powershell.exe -NoProfile -ExecutionPolicy Bypass -File ".\Iniciar_GT.ps1"
echo.
echo Inicializador encerrado.
pause
