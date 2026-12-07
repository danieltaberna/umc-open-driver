# Installs the UMC22 Open Driver (run elevated).
#  1. Backs up the Behringer 2.8.40 driver packages (they stay installed so you can switch back).
#  2. Trusts the driver-catalog certificate (LocalMachine Root + TrustedPublisher).
#  3. Binds the UMC22 to WinUSB (ASIO mode).
#  4. Registers the ASIO driver and starts the umc22 service at sign-in.
param([string]$Root = (Split-Path -Parent (Split-Path -Parent $MyInvocation.MyCommand.Path)),
      [string]$Log)
$ErrorActionPreference = 'Stop'
if ($Log) { Start-Transcript -Path $Log -Force | Out-Null }
try {
    $bin = Join-Path $Root 'build\bin\Release'
    if (-not (Test-Path $bin)) { $bin = Join-Path $Root 'bin' }
    $setup = Join-Path $bin 'umc22_setup.exe'
    if (-not (Test-Path $setup)) { throw "umc22_setup.exe not found in $bin" }

    $backup = Join-Path $Root 'backup\behringer-2.8.40'
    if (-not (Test-Path $backup)) {
        New-Item -ItemType Directory -Force $backup | Out-Null
        $pkgs = (pnputil /enum-drivers | Out-String) -split "\r?\n\r?\n" | Where-Object { $_ -match 'busb2902\.inf|busbwdm\.inf' }
        foreach ($p in $pkgs) {
            if ($p -match 'Published Name:\s+(oem\d+\.inf)') {
                pnputil /export-driver $Matches[1] $backup | Out-Null
                Write-Host "Backed up $($Matches[1]) to $backup"
            }
        }
    }

    $cer = Join-Path $Root 'driver\umc22_driver.cer'
    foreach ($store in 'Root', 'TrustedPublisher') {
        Import-Certificate -FilePath $cer -CertStoreLocation "Cert:\LocalMachine\$store" | Out-Null
    }
    Write-Host 'Trusted driver certificate.'

    & $setup asio-mode (Join-Path $Root 'driver\umc22_winusb.inf')
    if ($LASTEXITCODE) { throw "umc22_setup asio-mode failed ($LASTEXITCODE)" }

    $asio = Join-Path $bin 'umc22_asio.dll'
    if (Test-Path $asio) { & "$env:windir\System32\regsvr32.exe" /s $asio; Write-Host 'Registered ASIO driver "UMC22".' }
    # 32-bit hosts: the 32-bit DLL must sit next to umc22svc.exe (it starts the same service).
    $asio32 = Join-Path $bin 'umc22_asio32.dll'
    $built32 = Join-Path $Root 'build32\bin\Release\umc22_asio32.dll'
    if (-not (Test-Path $asio32) -and (Test-Path $built32)) { Copy-Item $built32 $asio32 }
    if (Test-Path $asio32) { & "$env:windir\SysWOW64\regsvr32.exe" /s $asio32; Write-Host 'Registered 32-bit ASIO driver.' }

    # Start the service at sign-in. It is NOT started from here: an elevated service would create
    # its shared objects at high integrity and normal (non-elevated) DAWs could not open them.
    # The ASIO driver also starts it on demand.
    $svc = Join-Path $bin 'umc22svc.exe'
    Set-ItemProperty 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Run' -Name umc22svc -Value "`"$svc`""
    Write-Host 'umc22svc will start at sign-in.'

    & $setup status
} finally {
    if ($Log) { Stop-Transcript | Out-Null }
}
