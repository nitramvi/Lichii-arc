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
    [string]$TituloId = '0400486024DEC000',
    # Con -Slot slot_05 se copian solo ese slot, account.sav y option.sav (queda como unica partida).
    [string]$Slot = '',
    [int]$TopeTempC = 90,
    # Escala de la escena de OoT para el banco (vacio = la del preset; 0.95 = mismos pixeles que HeyListen 1728x1080)
    [string]$EscalaOot = ''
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
    if ($Slot -ne '') {
        foreach ($f in @('account.sav', 'option.sav', $Slot)) {
            $src = Join-Path $Partida $f
            if (Test-Path $src) { Copy-Item $src $saveDir -Recurse } else { Write-Warning "No esta $src" }
        }
    } else {
        Copy-Item (Join-Path $Partida '*') $saveDir -Recurse
    }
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
if ($EscalaOot -ne '') { $env:BANCO_OOT_RENDER_SCALE = $EscalaOot } else { Remove-Item Env:BANCO_OOT_RENDER_SCALE -ErrorAction SilentlyContinue }
$env:PRUEBA_JUEGO = $Juego
$lanzador = Join-Path $Lichii 'PRUEBA-banco.bat'
if (-not (Test-Path $lanzador)) { $lanzador = Join-Path $Lichii 'PRUEBA.bat' }
Start-Process -FilePath $lanzador -WorkingDirectory $Lichii -WindowStyle Minimized

# Esperar el arranque (puede incluir el precompilado) hasta que el TAS empiece.
$proc = $null
$limite = $inicio.AddMinutes($TopeArranqueMin)
while ((Get-Date) -lt $limite) {
    Start-Sleep 2
    # Lichii cambia de proceso al arrancar: tomar siempre el lichii-prueba vivo mas nuevo.
    $vivo = Get-Process lichii-prueba -ErrorAction SilentlyContinue | Sort-Object StartTime -Descending | Select-Object -First 1
    if ($vivo) { $proc = $vivo }
    elseif ($proc -and ((Get-Date) - $inicio).TotalSeconds -gt 60) { throw 'Lichii se cerro antes de empezar la ruta (ver el log).' }
    # Solo vale el log de esta corrida (el anterior ya tiene la linea del TAS).
    if ((Test-Path $log) -and (Get-Item $log).LastWriteTime -gt $inicio -and
        (Select-String -Path $log -Pattern 'TAS autostart: playing' -Quiet)) { break }
}
if ((Get-Date) -ge $limite) { throw "Sin primer cuadro tras $TopeArranqueMin min." }
$tasStart = Get-Date
Write-Host ("Ruta empezada a los {0:N0} s del arranque" -f ($tasStart - $inicio).TotalSeconds)
# Memoria del proceso cada 5 s mientras corre la ruta (segundos desde que empezo, GB).
$mem = New-Object System.Collections.Generic.List[object]
# El TAS avanza un paso por cuadro presentado: a menos fps la ruta dura mas que $segundos.
# Esperar la ultima marca en el log (tope: 8 veces la ruta) y recien ahi correr -Minutos.
$marcasRuta = @(Get-Content $Ruta | Where-Object { ($_ -replace '#.*$', '').Trim() -eq 'marca' }).Count
$tope = $tasStart.AddSeconds(8 * $segundos + 60)
$fin = $null
while (-not $proc.HasExited -and ($fin -eq $null -or (Get-Date) -lt $fin)) {
    if ($fin -eq $null) {
        $hechas = @(Select-String -Path $log -Pattern 'LICHII_MARK \d+ requested').Count
        if ($hechas -ge $marcasRuta -or (Get-Date) -gt $tope) { $fin = (Get-Date).AddSeconds($Minutos * 60) }
    }
    # Parar si se calienta de mas (regla de Pedro 28/12): ultima temperatura del log.
    $calor = Select-String -Path $log -Pattern 'thermal_zone_max_c=(\d+)' | Select-Object -Last 1
    if ($calor -and [int]$calor.Matches[0].Groups[1].Value -ge $TopeTempC) {
        Write-Warning "Temperatura $($calor.Matches[0].Groups[1].Value) C: corto la corrida."
        break
    }
    $proc.Refresh()
    $mem.Add([pscustomobject]@{ t = ((Get-Date) - $tasStart).TotalSeconds; priv = $proc.PrivateMemorySize64 / 1GB; ws = $proc.WorkingSet64 / 1GB })
    Start-Sleep 5
}

# Cerrar como una persona (la ventana), y a la fuerza si no cierra en 60 s.
if ($proc -and -not $proc.HasExited) {
    $proc.CloseMainWindow() | Out-Null
    if (-not $proc.WaitForExit(60000)) { $proc.Kill() }
}
# Antes de devolver la partida, que no quede ningun Lichii abierto.
Get-Process lichii-prueba -ErrorAction SilentlyContinue | ForEach-Object { if (-not $_.WaitForExit(15000)) { $_.Kill() } }
[W.P]::SetThreadExecutionState([uint32]'0x80000000') | Out-Null
Devolver-Partida

$out = Join-Path $env:USERPROFILE ("Desktop\ns2\claude-trazas\lichii\{0:yyyy-MM-dd_HH-mm}" -f $inicio)
New-Item -ItemType Directory -Force $out | Out-Null
Copy-Item $log $out
if (Test-Path $shots) {
    Get-ChildItem $shots -Filter 'lichii_mark_*' | Where-Object { $_.LastWriteTime -ge $inicio } | Move-Item -Destination $out
}

# Resumen por tramo entre marcas (LICHII_MARK): ventanas de LICHII_POWER / LICHII_GPU /
# Nx2StutterSummary cuyo final cae en el tramo. Tiempos del log en segundos desde el arranque.
$logOut = Join-Path $out 'eden_log.txt'
$t = { param($line) if ($line -match '^\[\s*(\d+)\.(\d+)\]') { [double]"$($Matches[1]).$($Matches[2])" } else { $null } }
$tasLog = (Select-String -Path $logOut -Pattern 'TAS autostart: playing' | Select-Object -First 1)
$tas0 = if ($tasLog) { & $t $tasLog.Line } else { 0 }
$marks = @(Select-String -Path $logOut -Pattern 'LICHII_MARK (\d+) requested' | ForEach-Object { [pscustomobject]@{ n = [int]$_.Matches[0].Groups[1].Value; t = (& $t $_.Line) } })
$power = @(Select-String -Path $logOut -Pattern 'LICHII_POWER .*fps=([0-9.]+).*gpu_mhz=(\S+) gpu_w=(\S+).*battery_w=(\S+)' | ForEach-Object { $g = $_.Matches[0].Groups; [pscustomobject]@{ t = (& $t $_.Line); fps = [double]$g[1].Value; mhz = $g[2].Value; gw = $g[3].Value; bw = $g[4].Value } })
$gpu = @(Select-String -Path $logOut -Pattern 'LICHII_GPU .*gpu_ms=avg:([0-9.]+),max:([0-9.]+)' | ForEach-Object { [pscustomobject]@{ t = (& $t $_.Line); avg = [double]$_.Matches[0].Groups[1].Value; max = [double]$_.Matches[0].Groups[2].Value } })
$stut = @(Select-String -Path $logOut -Pattern 'Nx2StutterSummary .*over33=(\d+) over100=(\d+)' | ForEach-Object { [pscustomobject]@{ t = (& $t $_.Line); o33 = [int]$_.Matches[0].Groups[1].Value; o100 = [int]$_.Matches[0].Groups[2].Value } })
$hitches = @(Select-String -Path $logOut -Pattern 'LICHII_HITCH' | ForEach-Object { [pscustomobject]@{ t = (& $t $_.Line); line = $_.Line } })
function Num($v) { $d = 0.0; if ([double]::TryParse("$v", [Globalization.NumberStyles]::Float, [Globalization.CultureInfo]::InvariantCulture, [ref]$d)) { $d } else { $null } }
$res = New-Object System.Collections.Generic.List[string]
$ver = Join-Path $Lichii 'lichii-prueba.version'
$res.Add("build: " + ((Select-String -Path $logOut -Pattern 'build-\d+\S*' | Select-Object -First 1).Matches.Value) +
    $(if (Test-Path $ver) { " (lichii-prueba.version: $((Get-Content $ver -TotalCount 1).Trim()))" } else { '' }))
$bat = Get-CimInstance Win32_Battery -ErrorAction SilentlyContinue | Select-Object -First 1
$res.Add(("energia: {0}, bateria {1} %" -f ($(if ($bat.BatteryStatus -eq 2) { 'enchufada' } else { 'bateria' })), $bat.EstimatedChargeRemaining))
$res.Add("power_mode: " + ((Select-String -Path $logOut -Pattern 'power_mode=\S+' | Select-Object -First 1).Matches.Value))
for ($i = 0; $i + 1 -lt $marks.Count; $i++) {
    $a = $marks[$i].t; $b = $marks[$i + 1].t
    $in = { param($x) $x.t -gt $a -and $x.t -le $b }
    $p = @($power | Where-Object { & $in $_ }); $g = @($gpu | Where-Object { & $in $_ }); $s = @($stut | Where-Object { & $in $_ })
    $m = @($mem | Where-Object { $_.t -gt ($a - $tas0) -and $_.t -le ($b - $tas0) })
    $avg = { param($xs) $v = @($xs | ForEach-Object { Num $_ } | Where-Object { $_ -ne $null }); if ($v.Count) { '{0:N1}' -f ($v | Measure-Object -Average).Average } else { 'n/a' } }
    $res.Add(("marca {0}->{1} ({2:N0} s): fps={3} fps_min={4} gpu_ms={5} gpu_ms_max={6} >33ms={7} >100ms={8} hitch={9} gpu_mhz={10} gpu_w={11} bateria_w={12} privada_gb={13} ws_gb={14}" -f `
        $marks[$i].n, $marks[$i + 1].n, ($b - $a), (& $avg $p.fps), ('{0:N1}' -f ($p.fps | Measure-Object -Minimum).Minimum),
        (& $avg $g.avg), ('{0:N1}' -f ($g.max | Measure-Object -Maximum).Maximum),
        ($s.o33 | Measure-Object -Sum).Sum, ($s.o100 | Measure-Object -Sum).Sum, @($hitches | Where-Object { & $in $_ }).Count,
        (& $avg $p.mhz), (& $avg $p.gw), (& $avg $p.bw), (& $avg $m.priv), (& $avg $m.ws)))
}
$mem | Export-Csv -NoTypeInformation (Join-Path $out 'memoria.csv')
$hitches | ForEach-Object { $_.line } | Set-Content (Join-Path $out 'tirones.txt')
Set-Content (Join-Path $out 'resumen.txt') $res
$res | ForEach-Object { Write-Host $_ }
Write-Host "Todo en $out"
