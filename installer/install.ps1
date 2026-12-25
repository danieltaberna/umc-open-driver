# Installs the UMC22 Open Driver (run elevated).
#  1. Backs up the Behringer 2.8.40 driver packages (they stay installed so you can switch back).
#  2. Trusts the driver-catalog certificate (LocalMachine Root + TrustedPublisher). A release carries an
#     unsigned catalog: it is signed here with a certificate made on this PC, whose key is then deleted.
#  3. Binds the UMC22 to WinUSB (ASIO mode).
#  4. Registers the ASIO driver and starts the umc22 service at sign-in.
param([string]$Root = (Split-Path -Parent (Split-Path -Parent $MyInvocation.MyCommand.Path)),
      [switch]$NoAutostart, [string]$Log)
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
            if ($p -match '\b(oem\d+\.inf)') {
                pnputil /export-driver $Matches[1] $backup | Out-Null
                Write-Host "Backed up $($Matches[1]) to $backup"
            }
        }
    }

    $driver = Join-Path $Root 'driver'
    $cer = Join-Path $driver 'umc22_driver.cer'
    $unsigned = Join-Path $driver 'umc22_winusb.unsigned.cat'
    if (Test-Path $unsigned) {
        # Reinstalling with the same INF keeps the first signature, so Windows sees the same package.
        $cat = Join-Path $driver 'umc22_winusb.cat'
        $stamp = Join-Path $driver 'signed-inf.sha256'
        $infHash = (Get-FileHash (Join-Path $driver 'umc22_winusb.inf') -Algorithm SHA256).Hash
        $current = (Test-Path $cat) -and (Test-Path $cer) -and (Test-Path $stamp) -and ((Get-Content $stamp) -eq $infHash)
        if (-not $current) {
            Copy-Item $unsigned $cat -Force
            $cert = New-SelfSignedCertificate -Type CodeSigningCert -Subject 'CN=UMC22 Open Driver (this PC)' `
                -CertStoreLocation Cert:\LocalMachine\My -KeyExportPolicy NonExportable `
                -KeyAlgorithm RSA -KeyLength 3072 -HashAlgorithm SHA256 -NotAfter (Get-Date).AddYears(20)
            try {
                $sig = Set-AuthenticodeSignature $cat $cert -HashAlgorithm SHA256
                if (-not $sig.SignerCertificate) { throw "signing the driver catalog failed: $($sig.StatusMessage)" }
                Export-Certificate -Cert $cert -FilePath $cer | Out-Null
            } finally {
                # The key must be gone before anything trusts the certificate: nobody can sign with it again.
                Remove-Item "Cert:\LocalMachine\My\$($cert.Thumbprint)" -DeleteKey
            }
            Set-Content $stamp $infHash -Encoding ascii
            Write-Host 'Signed the driver catalog for this PC and deleted the signing key.'
        }
    }
    foreach ($store in 'Root', 'TrustedPublisher') {
        Import-Certificate -FilePath $cer -CertStoreLocation "Cert:\LocalMachine\$store" | Out-Null
    }
    Write-Host 'Trusted driver certificate.'

    $replug = $false
    & $setup asio-mode (Join-Path $Root 'driver\umc22_winusb.inf') | ForEach-Object {
        Write-Host $_
        if ($_ -match 'reboot is required') { $replug = $true } # another driver held the device: a replug is enough
    }
    if ($LASTEXITCODE -eq 3) {
        Write-Warning 'No UMC22 is connected. Plug it in, then press "Use the UMC22 with this app" in Settings > General.'
    } elseif ($LASTEXITCODE) { throw "umc22_setup asio-mode failed ($LASTEXITCODE)" }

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
    if (-not $NoAutostart) { # the setup exe does this as the signed-in user instead
        Set-ItemProperty 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Run' -Name umc22svc -Value "`"$svc`""
        Write-Host 'umc22svc will start at sign-in.'
    }

    & $setup status
    if ($replug) { Write-Host 'Unplug the UMC22 and plug it back in to finish.' }
} finally {
    if ($Log) { Stop-Transcript | Out-Null }
}
if ($replug) { exit 10 } # the setup exe shows this as a message
