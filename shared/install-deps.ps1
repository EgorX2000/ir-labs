param([switch]$GoogleTestOnly)

$ErrorActionPreference = "Stop"

function Invoke-Checked([string]$Tool, [string[]]$ToolArgs) {
    & $Tool @ToolArgs
    if ($LASTEXITCODE -ne 0) { throw "$Tool exited with $LASTEXITCODE" }
}

$deps = (New-Item -ItemType Directory -Force -Path (Join-Path $PSScriptRoot ".deps")).FullName
$install = Join-Path $deps "install"

function Get-Source([string]$Archive, [string]$Url, [string]$Sha) {
    $target = Join-Path $deps $Archive
    if (-not (Test-Path -LiteralPath $target)) {
        $partial = "$target.part"
        Invoke-Checked curl.exe @("-fLsS", "--max-time", "180", "-o", $partial, $Url)
        if ((Get-FileHash -Algorithm SHA256 -LiteralPath $partial).Hash -ne $Sha) {
            throw "Checksum failed for $Archive"
        }
        Move-Item -LiteralPath $partial -Destination $target
    }
    if ((Get-FileHash -Algorithm SHA256 -LiteralPath $target).Hash -ne $Sha) {
        throw "Checksum failed for $Archive"
    }
    Invoke-Checked tar.exe @("-xf", $target, "-C", $deps)
}

Get-Source "googletest-1.17.0.tar.gz" "https://codeload.github.com/google/googletest/tar.gz/refs/tags/v1.17.0" "65FAB701D9829D38CB77C14ACDC431D2108BFDBF8979E40EB8AE567EDF10B27C"
$gtestBuild = Join-Path $deps "googletest-release"
Invoke-Checked cmake @("-S", (Join-Path $deps "googletest-1.17.0"), "-B", $gtestBuild, "-G", "Ninja",
    "-DCMAKE_BUILD_TYPE=Release", "-DBUILD_SHARED_LIBS=OFF", "-DBUILD_GMOCK=OFF", "-DINSTALL_GTEST=ON")
Invoke-Checked cmake @("--build", $gtestBuild, "--parallel", "4")
Invoke-Checked cmake @("--install", $gtestBuild, "--prefix", $install)
if ($GoogleTestOnly) { return }

Get-Source "mongo-2.1.2.tar.gz" "https://codeload.github.com/mongodb/mongo-c-driver/tar.gz/refs/tags/2.1.2" "DF1280403326611DD3D8277A93BE2301FAE481C68CC749BB746D7BEA81417EE9"
Get-Source "yaml-0.2.5.tar.gz" "https://codeload.github.com/yaml/libyaml/tar.gz/refs/tags/0.2.5" "FA240DBF262BE053F3898006D502D514936C818E422AFDCF33921C63BED9BF2E"

$mongoBuild = Join-Path $deps "mongoc-release"
Invoke-Checked cmake @("-S", (Join-Path $deps "mongo-c-driver-2.1.2"), "-B", $mongoBuild, "-G", "Ninja",
    "-DCMAKE_BUILD_TYPE=Release", "-DBUILD_VERSION=2.1.2", "-DENABLE_STATIC=ON", "-DENABLE_SHARED=OFF",
    "-DENABLE_TESTS=OFF", "-DENABLE_EXAMPLES=OFF", "-DENABLE_SSL=OFF", "-DENABLE_SASL=OFF",
    "-DENABLE_SRV=OFF", "-DENABLE_ZLIB=OFF", "-DENABLE_SNAPPY=OFF", "-DENABLE_ZSTD=OFF",
    "-DENABLE_CLIENT_SIDE_ENCRYPTION=OFF", "-DENABLE_MONGODB_AWS_AUTH=OFF")
Invoke-Checked cmake @("--build", $mongoBuild, "--parallel", "6")
Invoke-Checked cmake @("--install", $mongoBuild, "--prefix", $install)

$yamlBuild = Join-Path $deps "libyaml-release"
Invoke-Checked cmake @("-S", (Join-Path $deps "libyaml-0.2.5"), "-B", $yamlBuild, "-G", "Ninja",
    "-DCMAKE_BUILD_TYPE=Release", "-DBUILD_SHARED_LIBS=OFF", "-DBUILD_TESTING=OFF")
Invoke-Checked cmake @("--build", $yamlBuild, "--parallel", "4")
Invoke-Checked cmake @("--install", $yamlBuild, "--prefix", $install)
