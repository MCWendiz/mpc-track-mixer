# Removes Track Mixer from MPC-HC's External Filters and deletes the installed filter.
# -RemoveSettings also deletes its settings (modes per folder, volumes per track name).
# Удаляет Track Mixer из MPC-HC.
param([switch]$RemoveSettings)
$ErrorActionPreference = 'Stop'

$names = 'mpc-hc64', 'mpc-hc'
if (Get-Process $names -ErrorAction SilentlyContinue) {
    Write-Host 'Закройте MPC-HC, удаление продолжится само... / Close MPC-HC to continue...' -ForegroundColor Yellow
    while (Get-Process $names -ErrorAction SilentlyContinue) { Start-Sleep -Milliseconds 500 }
}

$clsid = '{6FB109A4-A059-4983-BFAE-E061DC0A5A3E}'
foreach ($arch in 'x64', 'x86') {
    $base = "HKCU:\Software\MPC-HC\MPC-HC\Filters\$arch"
    $keys = @()
    for ($i = 0; Test-Path ($k = '{0}\{1:D4}' -f $base, $i); $i++) { $keys += $k }
    $ours = @($keys | Where-Object { (Get-ItemProperty $_).CLSID -eq $clsid })
    foreach ($k in $ours) { Remove-Item $k -Recurse }
    # renumber the remaining entries: MPC-HC stops reading at the first gap
    $n = 0
    foreach ($k in $keys) {
        if ($ours -contains $k) { continue }
        $want = '{0:D4}' -f $n
        if ((Split-Path $k -Leaf) -ne $want) { Rename-Item $k $want }
        $n++
    }
}
$dir = Join-Path $env:LOCALAPPDATA 'MPC Track Mixer'
if (Test-Path $dir) { Remove-Item $dir -Recurse -Force }
if ($RemoveSettings -and (Test-Path 'HKCU:\Software\MPC Track Mixer')) { Remove-Item 'HKCU:\Software\MPC Track Mixer' -Recurse }
Write-Host 'Track Mixer удалён / removed.' -ForegroundColor Green
