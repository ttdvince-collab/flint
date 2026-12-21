#!/bin/sh
set -eu

if [ "$(id -u)" -ne 0 ]; then
    echo "Run this with sudo: sudo sh uninstall.sh"
    exit 1
fi

esp=""
for candidate in /boot/efi /efi /boot; do
    if mountpoint -q "$candidate" 2>/dev/null && [ "$(findmnt -n -o FSTYPE "$candidate")" = "vfat" ]; then
        esp=$candidate
        break
    fi
done
target="${esp:+$esp/EFI/limine}"

if [ -n "$target" ] && [ -f "$target/entry.txt" ] && command -v efibootmgr >/dev/null 2>&1; then
    entry=$(cat "$target/entry.txt")
    efibootmgr --quiet --bootnum "$entry" --delete-bootnum && echo "Removed the firmware boot entry flint (Boot$entry)."
fi
if [ -f /etc/grub.d/41_flint ]; then
    rm -f /etc/grub.d/41_flint
    if command -v update-grub >/dev/null 2>&1; then
        update-grub >/dev/null 2>&1
    elif command -v grub-mkconfig >/dev/null 2>&1; then
        grub-mkconfig -o /boot/grub/grub.cfg >/dev/null 2>&1
    fi
    echo "Removed flint from the GRUB menu."
fi
if [ -n "$esp" ] && [ -d "$esp/flint" ]; then
    rm -rf "$esp/flint"
    echo "Removed flint's saved files from the EFI partition."
fi
if [ -n "$target" ] && [ -d "$target" ]; then
    rm -rf "$target"
    echo "Removed flint from the EFI partition."
else
    echo "flint was not installed."
fi
