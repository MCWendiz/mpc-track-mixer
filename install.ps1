# Installs Track Mixer for MPC-HC: copies the filter to %LOCALAPPDATA%\MPC Track Mixer and adds it to
# MPC-HC's External Filters as "Prefer" (64-bit MPC-HC, and 32-bit if it has been used on this PC).
# Устанавливает Track Mixer для MPC-HC.
$ErrorActionPreference = 'Stop'

function Find-Filter($arch) {
    foreach ($c in (Join-Path $PSScriptRoot "$arch\TrackMixer.ax"), (Join-Path $PSScriptRoot "bin\$arch\TrackMixer.ax")) {
        if (Test-Path $c) { return $c }
    }
    return $null
}

# MPC-HC rewrites its settings when it exits, so it has to be closed first
$names = 'mpc-hc64', 'mpc-hc'
if (Get-Process $names -ErrorAction SilentlyContinue) {
    Write-Host 'Закройте MPC-HC, установка продолжится сама... / Close MPC-HC to continue...' -ForegroundColor Yellow
    while (Get-Process $names -ErrorAction SilentlyContinue) { Start-Sleep -Milliseconds 500 }
}

$clsid = '{6FB109A4-A059-4983-BFAE-E061DC0A5A3E}'
$audio = '{73647561-0000-0010-8000-00AA00389B71}'   # MEDIATYPE_Audio
$pcm   = '{00000001-0000-0010-8000-00AA00389B71}'   # MEDIASUBTYPE_PCM
$float = '{00000003-0000-0010-8000-00AA00389B71}'   # MEDIASUBTYPE_IEEE_FLOAT
$root  = 'HKCU:\Software\MPC-HC\MPC-HC\Filters'
$dir   = Join-Path $env:LOCALAPPDATA 'MPC Track Mixer'
$done  = 0

foreach ($arch in 'x64', 'x86') {
    $src = Find-Filter $arch
    if (-not $src) { continue }
    $base = "$root\$arch"
    # 64-bit: always; 32-bit: only if a 32-bit MPC-HC has saved its filter list here before
    if ($arch -eq 'x86' -and -not (Test-Path $base)) { continue }

    $destDir = Join-Path $dir $arch
    if (-not (Test-Path $destDir)) { New-Item -ItemType Directory $destDir | Out-Null }
    $dest = Join-Path $destDir 'TrackMixer.ax'
    Copy-Item $src $dest -Force
    Unblock-File $dest -ErrorAction SilentlyContinue

    if (-not (Test-Path $base)) { New-Item -Path $base -Force | Out-Null }
    # reuse our entry if it is there, otherwise take the first free number (MPC-HC stops reading at a gap)
    $i = 0
    while (Test-Path ($key = '{0}\{1:D4}' -f $base, $i)) {
        if ((Get-ItemProperty $key).CLSID -eq $clsid) { break }
        $i++
    }
    if (-not (Test-Path $key)) { New-Item -Path $key | Out-Null }
    Set-ItemProperty $key SourceType 1 -Type DWord      # external file
    Set-ItemProperty $key Enabled 1 -Type DWord
    Set-ItemProperty $key Name 'Track Mixer'
    Set-ItemProperty $key CLSID $clsid
    Set-ItemProperty $key Path $dest
    Set-ItemProperty $key LoadType 0 -Type DWord        # Prefer
    Set-ItemProperty $key Merit 0x00200001 -Type DWord
    $types = $audio, $pcm, $audio, $float
    for ($k = 0; $k -lt $types.Count; $k++) {
        Set-ItemProperty $key ('org{0:D4}' -f $k) $types[$k]
        Set-ItemProperty $key ('mod{0:D4}' -f $k) $types[$k]
    }
    Write-Host "OK ($arch): $dest"
    $done++
}

# an older version kept the filter directly in the folder
$old = Join-Path $dir 'TrackMixer.ax'
if ($done -and (Test-Path $old)) { Remove-Item $old -Force -ErrorAction SilentlyContinue }

if (-not $done) { throw 'TrackMixer.ax не найден рядом со скриптом / not found next to this script' }
Write-Host ''
Write-Host 'Готово. В MPC-HC: Воспроизведение -> Фильтры -> Track Mixer.' -ForegroundColor Green
Write-Host 'Done. In MPC-HC: Play -> Filters -> Track Mixer.' -ForegroundColor Green
