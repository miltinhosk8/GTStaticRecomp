
# GRAN TURISMO 1 - INICIALIZADOR AVANCADO

Set-Location $PSScriptRoot
Clear-Host

Write-Host "========================================" -ForegroundColor Cyan
Write-Host "       GRAN TURISMO 1 - MONITOR" -ForegroundColor Green
Write-Host "========================================" -ForegroundColor Cyan

# MENU DE LOG
Write-Host ""
Write-Host "1 - ESCOLHA O TIPO DE LOG" -ForegroundColor Yellow
Write-Host ""
Write-Host "[1] NORMAL"
Write-Host "[2] DETALHADO (GT_PROFILE)"
Write-Host "[3] PROFUNDO (GT_PROFILE + HAZARDS)"
Write-Host "[4] SEM LOG"
Write-Host ""

do {
    $OpcaoLog = Read-Host "Escolha (1 a 4)"
} until ($OpcaoLog -in @("1","2","3","4"))

switch ($OpcaoLog) {
    "1" {
        $Nivel = "NORMAL"
        Remove-Item Env:\GT_PROFILE -ErrorAction SilentlyContinue
        Remove-Item Env:\GT_HAZARD_LOG -ErrorAction SilentlyContinue
    }
    "2" {
        $Nivel = "DETALHADO"
        $env:GT_PROFILE = "1"
        Remove-Item Env:\GT_HAZARD_LOG -ErrorAction SilentlyContinue
    }
    "3" {
        $Nivel = "PROFUNDO"
        $env:GT_PROFILE = "1"
        $env:GT_HAZARD_LOG = "1"
    }
    "4" {
        $Nivel = "SEM_LOG"
        Remove-Item Env:\GT_PROFILE -ErrorAction SilentlyContinue
        Remove-Item Env:\GT_HAZARD_LOG -ErrorAction SilentlyContinue
    }
}

# MENU DE THREADS
Write-Host ""
Write-Host "2 - THREADS DE RENDERIZACAO" -ForegroundColor Yellow
Write-Host ""
Write-Host "[1] AUTOMATICO"
Write-Host "[2] 2 THREADS"
Write-Host "[3] 4 THREADS"
Write-Host "[4] 6 THREADS"
Write-Host "[5] 8 THREADS"
Write-Host ""

do {
    $OpcaoGPU = Read-Host "Escolha (1 a 5)"
} until ($OpcaoGPU -in @("1","2","3","4","5"))

switch ($OpcaoGPU) {
    "1" {
        $Threads = "AUTO"
        Remove-Item Env:\GT_GPU_THREADS -ErrorAction SilentlyContinue
    }
    "2" {
        $Threads = "2"
        $env:GT_GPU_THREADS = "2"
    }
    "3" {
        $Threads = "4"
        $env:GT_GPU_THREADS = "4"
    }
    "4" {
        $Threads = "6"
        $env:GT_GPU_THREADS = "6"
    }
    "5" {
        $Threads = "8"
        $env:GT_GPU_THREADS = "8"
    }
}

Clear-Host

Write-Host "========================================" -ForegroundColor Cyan
Write-Host "       GRAN TURISMO 1 - INICIANDO" -ForegroundColor Green
Write-Host "========================================" -ForegroundColor Cyan
Write-Host ""
Write-Host "LOG: $Nivel"
Write-Host "GPU THREADS: $Threads"
Write-Host ""

if (-not (Test-Path ".\gt.exe")) {
    Write-Host "ERRO: gt.exe nao encontrado!" -ForegroundColor Red
    Read-Host "Pressione ENTER para sair"
    exit 1
}

if ($OpcaoLog -eq "4") {
    & ".\gt.exe"
}
else {
    $LogDir = Join-Path $PSScriptRoot "logs"
    New-Item -ItemType Directory -Path $LogDir -Force | Out-Null

    $Data = Get-Date -Format "yyyy-MM-dd_HH-mm-ss-fff"
    $LogFile = Join-Path $LogDir "GT_${Nivel}_${Threads}THREADS_$Data.log"

    function Registrar {
        param([string]$Mensagem)

        $Linha = "[$(Get-Date -Format 'HH:mm:ss.fff')] $Mensagem"
        Write-Host $Linha
        Add-Content -LiteralPath $LogFile -Value $Linha
    }

    Registrar "[SYSTEM] Inicializador iniciado"
    Registrar "[SYSTEM] Nivel: $Nivel"
    Registrar "[SYSTEM] GPU Threads: $Threads"
    Registrar "[SYSTEM] GT_PROFILE: $env:GT_PROFILE"
    Registrar "[SYSTEM] GT_HAZARD_LOG: $env:GT_HAZARD_LOG"
    Registrar "[SYSTEM] Iniciando gt.exe"

    try {
        & ".\gt.exe" 2>&1 | ForEach-Object {
            Registrar "[GAME] $_"
        }

        Registrar "[SYSTEM] Codigo de saida: $LASTEXITCODE"
    }
    catch {
        Registrar "[ERROR] $($_.Exception.Message)"
    }

    Write-Host ""
    Write-Host "Log salvo em:" -ForegroundColor Yellow
    Write-Host $LogFile
}

Write-Host ""
Read-Host "Pressione ENTER para sair"
