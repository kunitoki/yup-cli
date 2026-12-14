# Installs yup, the command line tool of YUP, on Windows.
#
#   irm https://raw.githubusercontent.com/kunitoki/yup-cli/main/install.ps1 | iex
#
# $env:YUP_VERSION      the version to install, the latest release otherwise
# $env:YUP_INSTALL_DIR  where to put the binary, ~\.yup\bin otherwise
# $env:YUP_RELEASES     where the releases are, https://github.com/kunitoki/yup-cli/releases otherwise

$ErrorActionPreference = "Stop"

$releases = if ($env:YUP_RELEASES) { $env:YUP_RELEASES } else { "https://github.com/kunitoki/yup-cli/releases" }
$directory = if ($env:YUP_INSTALL_DIR) { $env:YUP_INSTALL_DIR } else { Join-Path $HOME ".yup\bin" }
$platform = if ($env:PROCESSOR_ARCHITECTURE -eq "ARM64") { "windows-arm64" } else { "windows-x64" }
$base = if ($env:YUP_VERSION) { "$releases/download/v$($env:YUP_VERSION.TrimStart('v'))" } else { "$releases/latest/download" }

$archive = "yup-$platform.zip"
$temporary = Join-Path ([System.IO.Path]::GetTempPath()) ("yup-" + [System.Guid]::NewGuid())
New-Item -ItemType Directory -Path $temporary | Out-Null

try {
    Write-Host "Downloading $base/$archive"
    Invoke-WebRequest -Uri "$base/$archive" -OutFile (Join-Path $temporary $archive) -UseBasicParsing
    Invoke-WebRequest -Uri "$base/checksums.txt" -OutFile (Join-Path $temporary "checksums.txt") -UseBasicParsing

    # The archive is the one the release was published with
    $line = Get-Content (Join-Path $temporary "checksums.txt") | Where-Object { ($_ -split "\s+")[1] -eq $archive }
    if (-not $line) { throw "checksums.txt has no checksum for $archive" }

    $expected = ($line -split "\s+")[0]
    $actual = (Get-FileHash -Algorithm SHA256 (Join-Path $temporary $archive)).Hash.ToLower()
    if ($expected -ne $actual) { throw "$archive is not what was published: its checksum is $actual and not $expected" }

    Expand-Archive -Path (Join-Path $temporary $archive) -DestinationPath $temporary -Force
    New-Item -ItemType Directory -Path $directory -Force | Out-Null
    Move-Item -Path (Join-Path $temporary "yup.exe") -Destination (Join-Path $directory "yup.exe") -Force

    Write-Host "Installed $(& (Join-Path $directory 'yup.exe') version) in $directory"

    # The folder is added to the PATH of the user, for the terminals opened from now on
    $path = [Environment]::GetEnvironmentVariable("Path", "User")
    if (-not (($path -split ";") -contains $directory)) {
        [Environment]::SetEnvironmentVariable("Path", "$directory;$path", "User")
        Write-Host "Added $directory to your PATH: open a new terminal to use yup"
    }
}
finally {
    Remove-Item -Recurse -Force $temporary -ErrorAction SilentlyContinue
}
