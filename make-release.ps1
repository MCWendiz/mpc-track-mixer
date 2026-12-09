# Builds both filters and the setup, then puts the two release files into dist\:
#   MPC-Track-Mixer-<ver>-Setup.exe   one click: installs and says so
#   MPC-Track-Mixer-<ver>.zip         the filters, scripts and instructions, for a manual install
$ErrorActionPreference = 'Stop'
$root = $PSScriptRoot
$ver = ([regex]'TM_SETUP_VERSION L"([^"]+)"').Match((Get-Content "$root\setup\setup.h" -Raw)).Groups[1].Value

foreach ($arch in 'x64', 'x86') {
    cmd /c "`"$root\build.bat`" $arch" | Out-Host
    if ($LASTEXITCODE) { throw "build $arch failed" }
}

# the setup embeds bin\x64 and bin\x86\TrackMixer.ax
$vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
$vs = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
$obj = "$root\obj\setup"
New-Item -ItemType Directory -Force $obj, "$root\dist" | Out-Null
$exe = "$root\dist\MPC-Track-Mixer-$ver-Setup.exe"
$bat = @"
@echo off
call "$vs\VC\Auxiliary\Build\vcvarsall.bat" x64 >nul || exit /b 1
cd /d "$root\setup"
rc /nologo /fo "$obj\setup.res" setup.rc || exit /b 1
cl /nologo /O2 /MT /EHsc /std:c++17 /W3 /utf-8 /DUNICODE /D_UNICODE /DNOMINMAX /Fo"$obj\\" setup.cpp ..\src\Lang.cpp "$obj\setup.res" /Fe"$exe" /link /SUBSYSTEM:WINDOWS user32.lib shell32.lib ole32.lib advapi32.lib || exit /b 1
"@
$bat | Set-Content "$obj\build-setup.cmd" -Encoding ASCII
cmd /c "`"$obj\build-setup.cmd`"" | Out-Host
if ($LASTEXITCODE) { throw 'setup build failed' }

# manual-install package
$name = "MPC-Track-Mixer-$ver"
$stage = "$root\obj\$name"
if (Test-Path $stage) { Remove-Item $stage -Recurse -Force }
New-Item -ItemType Directory "$stage\x64", "$stage\x86" | Out-Null
Copy-Item "$root\bin\x64\TrackMixer.ax" "$stage\x64\"
Copy-Item "$root\bin\x86\TrackMixer.ax" "$stage\x86\"
Copy-Item "$root\install.cmd", "$root\install.ps1", "$root\uninstall.cmd", "$root\uninstall.ps1", "$root\INSTALL.txt", "$root\README.md", "$root\LICENSE" $stage
$zip = "$root\dist\$name.zip"
if (Test-Path $zip) { Remove-Item $zip }
Compress-Archive -Path $stage -DestinationPath $zip
Get-Item $exe, $zip | Select-Object Name, Length | Format-Table | Out-Host
