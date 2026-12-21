#!/bin/sh
set -eu

kit=$(cd "$(dirname "$0")" && pwd)
files="BOOTX64.EFI limine.conf flint.elf initrd.tar"

if [ "$(id -u)" -ne 0 ]; then
    echo "Run this with sudo: sudo sh install.sh"
    exit 1
fi
for file in $files; do
    if [ ! -f "$kit/$file" ]; then
        echo "The kit is missing $file. Run this from the flint-laptop folder."
        exit 1
    fi
done
if [ ! -d /sys/firmware/efi ]; then
    echo "This computer started in BIOS mode, not UEFI. flint's laptop kit needs UEFI."
    exit 1
fi
if command -v mokutil >/dev/null 2>&1 && mokutil --sb-state 2>/dev/null | grep -qi "enabled"; then
    echo "Secure Boot is on. Turn it off in the BIOS, or the laptop will refuse to start flint."
fi

esp=""
for candidate in /boot/efi /efi /boot; do
    if mountpoint -q "$candidate" 2>/dev/null && [ "$(findmnt -n -o FSTYPE "$candidate")" = "vfat" ]; then
        esp=$candidate
        break
    fi
done
if [ -z "$esp" ]; then
    echo "Could not find the EFI partition (looked at /boot/efi, /efi and /boot)."
    exit 1
fi

target="$esp/EFI/limine"
need=0
for file in $files; do
    need=$((need + $(stat -c %s "$kit/$file")))
done
free=$(df -B1 --output=avail "$esp" | tail -n 1 | tr -d ' ')
if [ "$free" -lt $((need + 4194304)) ]; then
    echo "The EFI partition has $((free / 1048576)) MB free and flint needs $((need / 1048576 + 4)) MB."
    exit 1
fi

mkdir -p "$target"
for file in $files; do
    cp "$kit/$file" "$target/$file"
done
echo "Copied flint to $target."

source_device=$(findmnt -n -o SOURCE "$esp")
uuid=$(blkid -s UUID -o value "$source_device" 2>/dev/null || true)

if command -v efibootmgr >/dev/null 2>&1; then
    if [ -f "$target/entry.txt" ]; then
        echo "flint was already installed; updated its files (boot entry $(cat "$target/entry.txt"))."
    else
        disk="/dev/$(lsblk -no PKNAME "$source_device" | head -n 1)"
        part=$(cat "/sys/class/block/$(basename "$source_device")/partition")
        order=$(efibootmgr | sed -n 's/^BootOrder: //p')
        efibootmgr --quiet --create --disk "$disk" --part "$part" --label flint --loader '\EFI\limine\BOOTX64.EFI'
        entry=$(efibootmgr | sed -n 's/^Boot\([0-9A-Fa-f]\{4\}\)\*\{0,1\} flint.*/\1/p' | tail -n 1)
        if [ -n "$entry" ]; then
            if [ -n "$order" ]; then
                efibootmgr --quiet --bootorder "$order,$entry"
            fi
            echo "$entry" > "$target/entry.txt"
            echo "Added the firmware boot entry flint (Boot$entry), after your current system."
        else
            echo "efibootmgr did not report the new entry; the GRUB menu entry below still works."
        fi
    fi
else
    echo "efibootmgr is not installed, so no firmware boot entry was added (sudo apt install efibootmgr)."
fi

if [ -d /etc/grub.d ] && [ -n "$uuid" ]; then
    cat > /etc/grub.d/41_flint <<GRUB
#!/bin/sh
exec tail -n +3 \$0
menuentry "flint" {
    insmod part_gpt
    insmod fat
    insmod chain
    search --no-floppy --fs-uuid --set=root $uuid
    chainloader /EFI/limine/BOOTX64.EFI
}
GRUB
    chmod +x /etc/grub.d/41_flint
    if command -v update-grub >/dev/null 2>&1; then
        update-grub >/dev/null 2>&1 && echo "Added flint to the GRUB menu."
    elif command -v grub-mkconfig >/dev/null 2>&1; then
        grub-mkconfig -o /boot/grub/grub.cfg >/dev/null 2>&1 && echo "Added flint to the GRUB menu."
    fi
fi

echo "Done. Restart and pick flint in the GRUB menu (hold Shift or press Esc while starting if the menu"
echo "is hidden), or in the firmware boot menu (often F12, F9 or Esc)."
echo "Linux still starts normally if you do not pick flint. Run 'sudo sh uninstall.sh' to remove it."
