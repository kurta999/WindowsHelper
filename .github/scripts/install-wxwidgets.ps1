$ErrorActionPreference = 'Stop'

$version = '3.3.1'
$wxRoot = Join-Path $env:RUNNER_TEMP "wxWidgets-$version"
$sevenZip = Join-Path $env:ProgramFiles '7-Zip/7z.exe'
$archives = [ordered]@{
    "wxWidgets-$version-headers.7z" = '2c9eecb179a24c2eeeb55b4a09d869bf4019b3e124a8c8c6de5d8e82a0aa3e91'
    "wxMSW-${version}_vc14x_x64_Dev.7z" = 'a1f6be9aaa5f022e2b215fba42a41c3a533debc3f9a39874b9219b3ba2db6056'
    "wxMSW-${version}_vc14x_x64_ReleaseDLL.7z" = '7587068798f3d8a9abb83a9fb3c6779b862af7f95288259e37b830f511776a49'
}

foreach ($asset in $archives.GetEnumerator()) {
    $archive = Join-Path $env:RUNNER_TEMP $asset.Key
    $url = "https://github.com/wxWidgets/wxWidgets/releases/download/v$version/$($asset.Key)"
    & curl.exe --fail --silent --show-error --location --retry 3 --output $archive $url
    if ($LASTEXITCODE -ne 0) {
        throw "wxWidgets download failed for $($asset.Key) with exit code $LASTEXITCODE"
    }
    if ((Get-FileHash -LiteralPath $archive -Algorithm SHA256).Hash -ne $asset.Value) {
        throw "wxWidgets checksum mismatch for $($asset.Key)"
    }
    & $sevenZip x $archive "-o$wxRoot" -y -bso0
    if ($LASTEXITCODE -ne 0) {
        throw "wxWidgets extraction failed for $($asset.Key) with exit code $LASTEXITCODE"
    }
}

"WINDOWSHELPER_WX_ROOT=$wxRoot" >> $env:GITHUB_ENV
"WINDOWSHELPER_WX_LIB_DIR=$(Join-Path $wxRoot 'lib/vc14x_x64_dll')" >> $env:GITHUB_ENV
