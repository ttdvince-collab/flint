#Requires -RunAsAdministrator
$ErrorActionPreference = 'Stop'
$used = (Get-PSDrive -PSProvider FileSystem).Name
$letter = 'S', 'T', 'U', 'V', 'W' | Where-Object { $used -notcontains $_ } | Select-Object -First 1
if (-not $letter) {
    throw 'No free drive letter to mount the EFI partition on.'
}

mountvol "${letter}:" /S
try {
    $target = "${letter}:\EFI\limine"
    $entryFile = Join-Path $target 'entry.txt'
    if (Test-Path $entryFile) {
        $guid = (Get-Content $entryFile -Raw).Trim()
        bcdedit /delete $guid | Out-Null
        Write-Host "Removed the boot entry flint ($guid)."
    }
    $data = "${letter}:\flint"
    if (Test-Path $data) {
        Remove-Item -Recurse -Force $data
        Write-Host "Removed flint's saved files from the EFI partition."
    }
    if (Test-Path $target) {
        Remove-Item -Recurse -Force $target
        Write-Host 'Removed flint from the EFI partition.'
    } else {
        Write-Host 'flint was not installed.'
    }
} finally {
    mountvol "${letter}:" /D
}
