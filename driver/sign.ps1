# Builds and signs driver/umc22_winusb.cat with a local code-signing certificate.
# Run as the developer (no admin needed). Produces driver/umc22_driver.cer for the installer to trust.
# -Unsigned only builds the catalogue, for the setup exe: each PC signs it with a certificate of its own.
param([switch]$Unsigned, [string]$OutDir)
$ErrorActionPreference = 'Stop'
$here = Split-Path -Parent $MyInvocation.MyCommand.Path
if (-not $OutDir) { $OutDir = $here }
$kit  = Get-ChildItem 'C:\Program Files (x86)\Windows Kits\10\bin\10.*\x64\makecat.exe' | Sort-Object FullName | Select-Object -Last 1
if (-not $kit) { throw 'Windows SDK makecat.exe not found' }
$bin = $kit.DirectoryName
$subject = 'CN=UMC22 Open Driver (local)'

if (-not $Unsigned) {
    $cert = Get-ChildItem Cert:\CurrentUser\My | Where-Object { $_.Subject -eq $subject -and $_.NotAfter -gt (Get-Date) } | Select-Object -First 1
    if (-not $cert) {
        $cert = New-SelfSignedCertificate -Type CodeSigningCert -Subject $subject -CertStoreLocation Cert:\CurrentUser\My `
            -KeyAlgorithm RSA -KeyLength 3072 -HashAlgorithm SHA256 -NotAfter (Get-Date).AddYears(10)
    }
    Export-Certificate -Cert $cert -FilePath (Join-Path $here 'umc22_driver.cer') | Out-Null
}

$cdf = Join-Path $env:TEMP 'umc22_winusb.cdf'
@"
[CatalogHeader]
Name=umc22_winusb.cat
ResultDir=$OutDir
PublicVersion=0x0000001
EncodingType=0x00010001
CATATTR1=0x10010001:OSAttr:2:6.3,2:10.0

[CatalogFiles]
<hash>umc22_winusb.inf=$here\umc22_winusb.inf
<hash>umc22_winusb.infATTR1=0x10010001:OSAttr:2:6.3,2:10.0
"@ | Set-Content -Encoding ascii $cdf

& "$bin\makecat.exe" -v $cdf | Out-Null
if ($LASTEXITCODE) { throw "makecat failed ($LASTEXITCODE)" }
Remove-Item $cdf
if ($Unsigned) { return }
& "$bin\signtool.exe" sign /sha1 $cert.Thumbprint /s My /fd sha256 /q (Join-Path $OutDir 'umc22_winusb.cat')
if ($LASTEXITCODE) { throw "signtool failed ($LASTEXITCODE)" }
Write-Host "Signed umc22_winusb.cat with $($cert.Thumbprint)"
