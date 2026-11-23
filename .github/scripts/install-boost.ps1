$ErrorActionPreference = 'Stop'

$version = '1.92.0'
$installerName = 'boost_1_92_0-msvc-14.5-64.exe'
$expectedSha256 = '07e494e8a0da9eb6a055174a3eb68892365e6e102df0283a6c6605f731a9b6f7'
$installer = Join-Path $env:RUNNER_TEMP $installerName
$boostRoot = Join-Path $env:RUNNER_TEMP "boost-$version"

$installerUrl = "https://archives.boost.io/release/$version/binaries/$installerName"
& curl.exe --fail --silent --show-error --location --retry 3 --output $installer $installerUrl
if ($LASTEXITCODE -ne 0) {
    throw "Boost download failed with exit code $LASTEXITCODE"
}
if ((Get-FileHash -LiteralPath $installer -Algorithm SHA256).Hash -ne $expectedSha256) {
    throw "Boost installer checksum mismatch"
}

$setupArgs = '/VERYSILENT', '/SUPPRESSMSGBOXES', '/NORESTART', '/SP-', ('/DIR="{0}"' -f $boostRoot)
$setup = Start-Process -FilePath $installer -WindowStyle Hidden -Wait -PassThru -ArgumentList $setupArgs
if ($setup.ExitCode -ne 0) {
    throw "Boost installer failed with exit code $($setup.ExitCode)"
}

$boostConfigDir = Join-Path $boostRoot "lib64-msvc-14.5/cmake/Boost-$version"
if (-not (Test-Path -LiteralPath (Join-Path $boostConfigDir 'BoostConfig.cmake') -PathType Leaf)) {
    throw "Boost CMake package was not found in $boostConfigDir"
}
"WINDOWSHELPER_BOOST_DIR=$boostConfigDir" >> $env:GITHUB_ENV
