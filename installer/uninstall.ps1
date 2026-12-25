# Removes the UMC22 Open Driver and returns the UMC22 to Windows' own class driver (run elevated).
param([string]$Root = (Split-Path -Parent (Split-Path -Parent $MyInvocation.MyCommand.Path)),
      [switch]$RestoreBehringer, [string]$Log)
$ErrorActionPreference = 'Stop'
if ($Log) { Start-Transcript -Path $Log -Force | Out-Null }
try {
    $bin = Join-Path $Root 'build\bin\Release'
    if (-not (Test-Path $bin)) { $bin = Join-Path $Root 'bin' }
    Get-Process umc22svc, Umc22Panel -ErrorAction SilentlyContinue | Stop-Process -Force
    Remove-ItemProperty 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Run' -Name umc22svc -ErrorAction SilentlyContinue

    $asio = Join-Path $bin 'umc22_asio.dll'
    if (Test-Path $asio) { & "$env:windir\System32\regsvr32.exe" /s /u $asio }
    $asio32 = Join-Path $bin 'umc22_asio32.dll'
    if (Test-Path $asio32) { & "$env:windir\SysWOW64\regsvr32.exe" /s /u $asio32 }

    & (Join-Path $bin 'umc22_setup.exe') windows-mode
    $pkgs = (pnputil /enum-drivers | Out-String) -split "\r?\n\r?\n" | Where-Object { $_ -match 'umc22_winusb\.inf' }
    foreach ($p in $pkgs) { if ($p -match '\b(oem\d+\.inf)') { pnputil /delete-driver $Matches[1] /uninstall | Out-Null } }

    $cer = Join-Path $Root 'driver\umc22_driver.cer'
    if (Test-Path $cer) {
        $thumb = (New-Object Security.Cryptography.X509Certificates.X509Certificate2 $cer).Thumbprint
        foreach ($store in 'Root', 'TrustedPublisher') { Remove-Item "Cert:\LocalMachine\$store\$thumb" -ErrorAction SilentlyContinue }
    }
    # Certificates made on this PC by the setup exe.
    foreach ($store in 'Root', 'TrustedPublisher') {
        Get-ChildItem "Cert:\LocalMachine\$store" | Where-Object Subject -eq 'CN=UMC22 Open Driver (this PC)' | Remove-Item
    }

    if ($RestoreBehringer) {
        Get-ChildItem (Join-Path $Root 'backup\behringer-2.8.40') -Recurse -Filter busb2902.inf | ForEach-Object { pnputil /add-driver $_.FullName /install }
    }
    & (Join-Path $bin 'umc22_setup.exe') status
} finally {
    if ($Log) { Stop-Transcript | Out-Null }
}
