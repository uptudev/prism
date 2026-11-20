$ErrorActionPreference = "Stop"
Set-Location -LiteralPath $PSScriptRoot
Import-Module "C:\Program Files\Microsoft Visual Studio\2022\Community\Common7\Tools\Microsoft.VisualStudio.DevShell.dll"
Enter-VsDevShell -VsInstallPath "C:\Program Files\Microsoft Visual Studio\2022\Community" -Arch amd64 -HostArch amd64 -SkipAutomaticLocation


# Configure the project
cmake -B build -S . -DCMAKE_BUILD_TYPE=Release

if ($LASTEXITCODE -ne 0) {
    Write-Error "Configuration failed!"
    Read-Host "Press Enter to continue..."
    Exit $LASTEXITCODE
}

# Build the project
cmake --build build --parallel

if ($LASTEXITCODE -ne 0) {
    Write-Error "Build failed!"
    Read-Host "Press Enter to continue..."
    Exit $LASTEXITCODE
}

Write-Output "Build completed successfully!"
