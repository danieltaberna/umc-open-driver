# Builds everything from source and packs out\UMC22-Open-Driver-Setup-<version>.exe (no admin needed).
# Needs the README's build requirements plus Inno Setup 6. It never touches build\, so the driver
# in use on this PC keeps running.
param([string]$Version = '0.1.0-beta')
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent (Split-Path -Parent $MyInvocation.MyCommand.Path)
$out = Join-Path $root 'out'
$stage = Join-Path $out 'stage'
$bin = Join-Path $stage 'bin'

function Invoke-Checked([string]$Exe, [string[]]$Arguments) {
    & $Exe @Arguments | Out-Host
    if ($LASTEXITCODE) { throw "$Exe failed ($LASTEXITCODE)" }
}
function Find-Tool([string]$Name, [string[]]$Paths) {
    foreach ($p in $Paths) { if (Test-Path $p) { return $p } }
    $c = Get-Command $Name -ErrorAction SilentlyContinue
    if ($c) { return $c.Source }
    throw "$Name not found"
}

$vsInstaller = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer"
$env:PATH = "$vsInstaller;$env:PATH" # the panel's NativeAOT link step needs vswhere
$vs = & "$vsInstaller\vswhere.exe" -latest -property installationPath
$cmake = Find-Tool 'cmake' "$vs\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe"
$dotnet = Find-Tool 'dotnet' "$env:LOCALAPPDATA\Microsoft\dotnet\dotnet.exe"
$iscc = Find-Tool 'ISCC' "${env:ProgramFiles(x86)}\Inno Setup 6\ISCC.exe", "$env:LOCALAPPDATA\Programs\Inno Setup 6\ISCC.exe"

if (Test-Path $stage) { Remove-Item $stage -Recurse -Force }
New-Item -ItemType Directory -Force $bin, "$stage\driver", "$stage\installer" | Out-Null

Invoke-Checked $cmake @('-S', $root, '-B', "$out\x64", '-G', 'Visual Studio 18 2026', '-A', 'x64')
Invoke-Checked $cmake @('--build', "$out\x64", '--config', 'Release')
Invoke-Checked "$out\x64\bin\Release\umc22_tests.exe" @()
Invoke-Checked $cmake @('-S', $root, '-B', "$out\x86", '-G', 'Visual Studio 18 2026', '-A', 'Win32')
Invoke-Checked $cmake @('--build', "$out\x86", '--config', 'Release', '--target', 'umc22_asio')
Invoke-Checked $dotnet @('publish', "$root\src\panel\Umc22Panel.csproj", '-c', 'Release', '-r', 'win-x64', '-p:Platform=x64', '-o', "$bin\panel")
Get-ChildItem "$bin\panel" -Recurse -Filter *.pdb | Remove-Item

Copy-Item "$out\x64\bin\Release\umc22svc.exe", "$out\x64\bin\Release\umc22_setup.exe", "$out\x64\bin\Release\umc22_probe.exe",
    "$out\x64\bin\Release\umc22_asio.dll", "$out\x86\bin\Release\umc22_asio32.dll" $bin
Copy-Item "$root\installer\install.ps1", "$root\installer\uninstall.ps1" "$stage\installer"
Copy-Item "$root\LICENSE", "$root\README.md", "$root\assets\umc22.ico" $stage
Copy-Item "$root\driver\umc22_winusb.inf" "$stage\driver"
& "$root\driver\sign.ps1" -Unsigned -OutDir "$stage\driver"
Move-Item "$stage\driver\umc22_winusb.cat" "$stage\driver\umc22_winusb.unsigned.cat"

Invoke-Checked $iscc @('/Qp', "/DStage=$stage", "/DVersion=$Version", "/O$out", "$root\installer\umc22.iss")
$exe = Get-Item "$out\UMC22-Open-Driver-Setup-$Version.exe"
Write-Host "$($exe.FullName)  $([math]::Round($exe.Length / 1MB)) MB"
Write-Host "SHA-256 $((Get-FileHash $exe.FullName).Hash)"
