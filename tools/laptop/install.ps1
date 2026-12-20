#Requires -RunAsAdministrator
$ErrorActionPreference = 'Stop'
$kit = $PSScriptRoot
$files = 'BOOTX64.EFI', 'limine.conf', 'flint.elf', 'initrd.tar'
foreach ($file in $files) {
    if (-not (Test-Path (Join-Path $kit $file))) {
        throw "The kit is missing $file. Run this from the flint-laptop folder."
    }
}

try {
    if (Confirm-SecureBootUEFI) {
        Write-Host 'Secure Boot is on. Turn it off in the BIOS, or the laptop will refuse to start flint.' -ForegroundColor Yellow
    }
} catch {
    Write-Host 'Could not read the Secure Boot state. If flint does not start, turn Secure Boot off.' -ForegroundColor Yellow
}

$used = (Get-PSDrive -PSProvider FileSystem).Name
$letter = 'S', 'T', 'U', 'V', 'W' | Where-Object { $used -notcontains $_ } | Select-Object -First 1
if (-not $letter) {
    throw 'No free drive letter to mount the EFI partition on.'
}

mountvol "${letter}:" /S
try {
    $target = "${letter}:\EFI\limine"
    $need = ($files | ForEach-Object { (Get-Item (Join-Path $kit $_)).Length } | Measure-Object -Sum).Sum
    $free = ([System.IO.DriveInfo]::new($letter)).AvailableFreeSpace
    if ($free -lt $need + 4MB) {
        throw ('The EFI partition has {0} MB free and flint needs {1} MB.' -f [int]($free / 1MB), [int]($need / 1MB))
    }
    New-Item -ItemType Directory -Force -Path $target | Out-Null
    foreach ($file in $files) {
        Copy-Item (Join-Path $kit $file) -Destination $target -Force
    }
    $entryFile = Join-Path $target 'entry.txt'
    if (Test-Path $entryFile) {
        $guid = (Get-Content $entryFile -Raw).Trim()
        Write-Host "flint was already installed; updated its files (boot entry $guid)."
    } else {
        $output = bcdedit /copy '{bootmgr}' /d 'flint'
        $guid = [regex]::Match(($output -join ' '), '\{[0-9a-fA-F-]{36}\}').Value
        if (-not $guid) {
            throw "bcdedit did not create a boot entry: $output"
        }
        bcdedit /set $guid path '\EFI\limine\BOOTX64.EFI' | Out-Null
        bcdedit /set '{fwbootmgr}' displayorder $guid /addlast | Out-Null
        Set-Content -Path $entryFile -Value $guid
        Write-Host "Added the boot entry flint ($guid)."
    }
} finally {
    mountvol "${letter}:" /D
}

Write-Host 'Done. Restart, open the boot menu (often F12, F9 or Esc) and choose flint.' -ForegroundColor Green
Write-Host 'Windows still starts normally if you do not pick flint. Run uninstall.ps1 to remove it.'
