
# GTStaticRecomp - Build Gran Turismo 1
# Extrai os dados, recompila o codigo MIPS e gera gt.exe

param(
    [string]$Disc,
    [ValidateSet("Release", "Debug")]
    [string]$Config = "Release"
)

$ErrorActionPreference = "Stop"
Set-Location $PSScriptRoot

# ==========================================
# 1. CONFIGURACAO DAS FERRAMENTAS
# ==========================================

$LLVM = "C:\llvm-mingw\llvm-mingw-20261020-msvcrt-x86_64\llvm-mingw-20261020-msvcrt-x86_64"

$PythonDir = "C:\Users\Hamilton\AppData\Local\Programs\Python\Python314"

$CMakeDir = "C:\cmake\bin"

$env:PATH = "$PythonDir;$LLVM\bin;$CMakeDir;$env:PATH"

Write-Host "Verificando ferramentas..." -ForegroundColor Cyan

$tools = @(
    "python",
    "cmake",
    "ninja",
    "x86_64-w64-mingw32-clang",
    "x86_64-w64-mingw32-clang++",
    "x86_64-w64-mingw32-windres"
)

foreach ($tool in $tools) {
    if (-not (Get-Command $tool -ErrorAction SilentlyContinue)) {
        throw "Ferramenta nao encontrada: $tool"
    }
    Write-Host "OK: $tool" -ForegroundColor Green
}

# ==========================================
# 2. EXTRACAO DOS DADOS DO DISCO
# ==========================================

if ($Disc) {
    if (-not (Test-Path -LiteralPath $Disc)) {
        throw "Imagem do jogo nao encontrada: $Disc"
    }

    Write-Host "Extraindo dados do Gran Turismo..." -ForegroundColor Cyan

    python tools/extract.py $Disc data

    if ($LASTEXITCODE -ne 0) {
        throw "Falha na extracao dos dados"
    }

    Set-Content -Path gt_disc.txt -Value $Disc -NoNewline
}

if (-not (Test-Path "data/exe/exes.json")) {
    throw "Dados nao encontrados. Execute com -Disc primeiro."
}

# ==========================================
# 3. RECOMPILACAO MIPS PARA C
# ==========================================

Write-Host "Iniciando recompilacao MIPS..." -ForegroundColor Cyan

python gen/recomp.py --data data --out build/gen

if ($LASTEXITCODE -ne 0) {
    throw "Falha na recompilacao MIPS"
}

# ==========================================
# 4. CONFIGURACAO CMAKE
# ==========================================

$bdir = "build/$($Config.ToLower())"

Write-Host "Configurando CMake..." -ForegroundColor Cyan

cmake -S . -B $bdir -G Ninja "-DCMAKE_BUILD_TYPE=$Config" `
    "-DCMAKE_C_COMPILER=x86_64-w64-mingw32-clang" `
    "-DCMAKE_CXX_COMPILER=x86_64-w64-mingw32-clang++" `
    "-DCMAKE_RC_COMPILER=x86_64-w64-mingw32-windres"

if ($LASTEXITCODE -ne 0) {
    throw "Falha na configuracao CMake"
}

# ==========================================
# 5. COMPILACAO WINDOWS
# ==========================================

Write-Host "Compilando Gran Turismo para Windows..." -ForegroundColor Cyan

cmake --build $bdir -j $env:NUMBER_OF_PROCESSORS

if ($LASTEXITCODE -ne 0) {
    throw "Falha na compilacao"
}

# ==========================================
# 6. COPIAR EXECUTAVEL
# ==========================================

if (-not (Test-Path "$bdir/gt.exe")) {
    throw "gt.exe nao foi encontrado apos a compilacao"
}

Copy-Item "$bdir/gt.exe" . -Force

Write-Host ""
Write-Host "COMPILACAO CONCLUIDA!" -ForegroundColor Green
Write-Host "Executavel gerado: $PSScriptRoot\gt.exe"
