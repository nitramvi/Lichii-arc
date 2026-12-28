# lichii-arc: banco sin nadie en el mando. Abre Lichii (C:\Lichii-dev, PRUEBA.bat) con un juego,
# toca botones con el TAS del emulador (LICHII_TAS_AUTOSTART) siguiendo una ruta de texto,
# mide (LICHII_DIAG: fps, ms de GPU, tirones) y guarda log + capturas en claude-trazas\lichii.
#
# Uso:  powershell -ExecutionPolicy Bypass -File lichii-kokiri.ps1 -Juego "F:\...\oot.nup" [-Ruta ruta-calibrar.txt] [-Minutos 3]
#
# La ruta (un comando por linea, # comenta):
#   espera <seg>                  nada apretado
#   toca <BOTON>[+<BOTON>]        apreta 0,15 s y suelta 0,35 s (A, B, X, Y, PLUS, MINUS, L, R, ZL, ZR, DUP, DDOWN, DLEFT, DRIGHT)
#   mantener <seg> <BOTONES|-> [lx ly [rx ry]]   ejes de -32767 a 32767 (ly positivo = adelante)
#   marca                         L3+R3: marca numerada en el log + captura (LICHII_DIAG)
# El TAS avanza un paso por cada lectura del mando del emulador; -Hz es cuantas por segundo
# (calibrarlo con ruta-calibrar.txt: las capturas tienen hora).
param(
    [Parameter(Mandatory = $true)][string]$Juego,
    [string]$Ruta = (Join-Path $PSScriptRoot 'ruta-calibrar.txt'),
    [double]$Minutos = 3,
    [int]$EsperaInicio = 20,
    [double]$Hz = 60,
    [string]$Lichii = 'C:\Lichii-dev',
    [int]$TopeArranqueMin = 90,
    # Carpeta con los archivos de una partida para usar en este banco (copia; la original no se toca).
    # La partida que ya tenga Lichii para ese juego se aparta y se devuelve al terminar.
    [string]$Partida = '',
    [string]$TituloId = '0400486024DEC000'
)
$ErrorActionPreference = 'Stop'

$map = @{ A='KEY_A'; B='KEY_B'; X='KEY_X'; Y='KEY_Y'; PLUS='KEY_PLUS'; MINUS='KEY_MINUS';
          L='KEY_L'; R='KEY_R'; ZL='KEY_ZL'; ZR='KEY_ZR'; DUP='KEY_DUP'; DDOWN='KEY_DDOWN';
          DLEFT='KEY_DLEFT'; DRIGHT='KEY_DRIGHT'; LSTICK='KEY_LSTICK'; RSTICK='KEY_RSTICK' }
function Keys([string]$s) {
    if ($s -eq '-' -or $s -eq '') { return 'NONE' }
    ($s.ToUpper() -split '\+' | ForEach-Object { if (-not $map.ContainsKey($_)) { throw "Boton desconocido: $_" }; $map[$_] }) -join ';'
}
$lines = New-Object System.Collections.Generic.List[string]
$frame = 0
$segundos = 0.0
function Add([double]$sec, [string]$keys, [int]$lx = 0, [int]$ly = 0, [int]$rx = 0, [int]$ry = 0) {
    $n = [math]::Max(1, [int][math]::Round($sec * $Hz))
    for ($i = 0; $i -lt $n; $i++) { $script:lines.Add("$($script:frame) $keys $lx;$ly $rx;$ry"); $script:frame++ }
    $script:segundos += $sec
}
foreach ($raw in Get-Content $Ruta) {
    $l = ($raw -replace '#.*$', '').Trim()
    if ($l -eq '') { continue }
    $p = $l -split '\s+'
    switch ($p[0].ToLower()) {
        'espera'   { Add ([double]$p[1]) 'NONE' }
        'toca'     { Add 0.15 (Keys $p[1]); Add 0.35 'NONE' }
        'marca'    { Add 0.2 'KEY_LSTICK;KEY_RSTICK'; Add 0.3 'NONE' }
        'mantener' {
            $ax = @(0, 0, 0, 0)
            for ($i = 3; $i -lt $p.Count -and $i -lt 7; $i++) { $ax[$i - 3] = [int]$p[$i] }
            Add ([double]$p[1]) (Keys $p[2]) $ax[0] $ax[1] $ax[2] $ax[3]
        }
        default    { throw "Comando desconocido en la ruta: $l" }
    }
}
Add 0.5 'NONE'

$tasDir = Join-Path $Lichii 'user\tas'
New-Item -ItemType Directory -Force $tasDir | Out-Null
Set-Content -Encoding ascii (Join-Path $tasDir 'script0-1.txt') $lines
Write-Host ("Ruta: {0} pasos, ~{1:N0} s" -f $frame, $segundos)

# Que Windows no se duerma ni apague la pantalla durante el banco.
Add-Type -Namespace W -Name P -MemberDefinition '[DllImport("kernel32.dll")] public static extern uint SetThreadExecutionState(uint f);'
[W.P]::SetThreadExecutionState([uint32]'0x80000003') | Out-Null

$saveDir = $null
$aparte = $null
if ($Partida -ne '') {
    $saveRoot = Join-Path $Lichii 'user\nand\user\save'
    $saveDir = Get-ChildItem $saveRoot -Recurse -Directory -ErrorAction SilentlyContinue |
        Where-Object { $_.Name -eq $TituloId } | Select-Object -First 1 -ExpandProperty FullName
    if (-not $saveDir) { throw "No encuentro la carpeta de partidas de $TituloId bajo $saveRoot (abrir el juego una vez en Lichii)." }
    $aparte = Join-Path $env:USERPROFILE ("Desktop\ns2\claude-trazas\lichii\partida-de-lichii-{0:yyyyMMdd-HHmmss}" -f (Get-Date))
    Copy-Item $saveDir $aparte -Recurse
    Remove-Item (Join-Path $saveDir '*') -Recurse -Force
    Copy-Item (Join-Path $Partida '*') $saveDir -Recurse
    Write-Host "Partida de Lichii apartada en $aparte; usando la copia de $Partida"
}
function Devolver-Partida {
    if ($script:aparte -and (Test-Path $script:aparte)) {
        Remove-Item (Join-Path $script:saveDir '*') -Recurse -Force
        Copy-Item (Join-Path $script:aparte '*') $script:saveDir -Recurse
        Remove-Item $script:aparte -Recurse -Force
        Write-Host 'Partida original de Lichii devuelta.'
        $script:aparte = $null
    }
}
trap { Devolver-Partida; break }

$log = Join-Path $Lichii 'user\log\eden_log.txt'
$shots = Join-Path $Lichii 'user\screenshots'
$inicio = Get-Date
$env:LICHII_DIAG = '1'
$env:LICHII_TAS_AUTOSTART = "$EsperaInicio"
$env:PRUEBA_JUEGO = $Juego
Start-Process -FilePath (Join-Path $Lichii 'PRUEBA.bat') -WorkingDirectory $Lichii -WindowStyle Minimized

# Esperar el arranque (puede incluir el precompilado) hasta que el TAS empiece.
$proc = $null
$limite = $inicio.AddMinutes($TopeArranqueMin)
while ((Get-Date) -lt $limite) {
    Start-Sleep 10
    if (-not $proc) { $proc = Get-Process lichii-prueba -ErrorAction SilentlyContinue | Select-Object -First 1 }
    if ($proc -and $proc.HasExited) { throw 'Lichii se cerro antes de empezar la ruta (ver el log).' }
    if ((Test-Path $log) -and (Select-String -Path $log -Pattern 'TAS autostart: playing' -Quiet)) { break }
}
if ((Get-Date) -ge $limite) { throw "Sin primer cuadro tras $TopeArranqueMin min." }
$tasStart = Get-Date
Write-Host ("Ruta empezada a los {0:N0} s del arranque" -f ($tasStart - $inicio).TotalSeconds)
Start-Sleep -Seconds ([int]($segundos + $Minutos * 60))

# Cerrar como una persona (la ventana), y a la fuerza si no cierra en 60 s.
if ($proc -and -not $proc.HasExited) {
    $proc.CloseMainWindow() | Out-Null
    if (-not $proc.WaitForExit(60000)) { $proc.Kill() }
}
[W.P]::SetThreadExecutionState([uint32]'0x80000000') | Out-Null
Devolver-Partida

$out = Join-Path $env:USERPROFILE ("Desktop\ns2\claude-trazas\lichii\{0:yyyy-MM-dd_HH-mm}" -f $inicio)
New-Item -ItemType Directory -Force $out | Out-Null
Copy-Item $log $out
if (Test-Path $shots) {
    Get-ChildItem $shots -Filter 'lichii_mark_*' | Where-Object { $_.LastWriteTime -ge $inicio } | Move-Item -Destination $out
}

# Resumen: fps y tirones de las ventanas del log despues de empezar la ruta.
$fps = Select-String -Path (Join-Path $out 'eden_log.txt') -Pattern 'LICHII_POWER .*fps=([0-9.]+)' | ForEach-Object { [double]$_.Matches[0].Groups[1].Value }
$sum = Select-String -Path (Join-Path $out 'eden_log.txt') -Pattern 'Nx2StutterSummary .*over33=(\d+) over100=(\d+)'
$o33 = ($sum | ForEach-Object { [int]$_.Matches[0].Groups[1].Value } | Measure-Object -Sum).Sum
$o100 = ($sum | ForEach-Object { [int]$_.Matches[0].Groups[2].Value } | Measure-Object -Sum).Sum
$hitch = (Select-String -Path (Join-Path $out 'eden_log.txt') -Pattern 'LICHII_HITCH').Count
$r = "ventanas={0} fps_prom={1:N1} fps_min={2:N1} cuadros>33ms={3} >100ms={4} LICHII_HITCH={5}" -f `
    $fps.Count, ($fps | Measure-Object -Average).Average, ($fps | Measure-Object -Minimum).Minimum, $o33, $o100, $hitch
Set-Content (Join-Path $out 'resumen.txt') $r
Write-Host $r
Write-Host "Todo en $out"
