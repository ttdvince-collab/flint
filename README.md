<p align="center"><img src="docs/boot.png" width="640" alt="flint boot screen"></p>

# flint

flint is a small x86_64 kernel written in C with a little NASM. It boots through
[Limine](https://github.com/limine-bootloader/limine), draws its own graphics on the
framebuffer, runs programs in ring 3 with separate address spaces, talks to the internet
through its own TCP/IP stack, and hosts a graphical desktop that runs as an ordinary user
process.

<p align="center"><img src="docs/desktop.png" width="800" alt="flint desktop running fetch"></p>

## What it does

| Area | Details |
| --- | --- |
| Boot | Limine protocol (BIOS and UEFI), 32-bit framebuffer, boot splash with the flint logo, serial log on COM1 |
| CPU | GDT with TSS and a double-fault IST stack, IDT with 256 NASM stubs, remapped 8259 PIC, 1000 Hz PIT |
| Memory | bitmap physical allocator built from the Limine memory map, 4-level paging with one address space per process, first-fit kernel heap |
| Input | PS/2 keyboard (scancode set 1, shift, caps lock, arrows) and PS/2 mouse through one event queue |
| Processes | ELF64 loader, preemptive round-robin scheduler, ring 3 with per-process kernel stacks, sleep, wait, exit, command-line arguments, faulting processes are killed without stopping the kernel |
| Syscalls | `int 0x80` with Linux-style register order: files, processes, time, memory, framebuffer, input, console, system info, DNS and TCP |
| Filesystem | in-memory filesystem loaded from a USTAR initrd; files can be created, written, read, listed and deleted while running |
| Network | Intel e1000 driver, Ethernet, ARP, IPv4, UDP, DHCP client, DNS resolver, TCP client with retransmission |
| Desktop | userspace compositor with draggable windows, taskbar, uptime clock, mouse cursor, a terminal with ANSI colors, a file browser and an about window |
| Programs | `fetch` (system info next to an ASCII flint logo), `web` (HTTP client that renders pages as text), `hello`, `crash` |

## Building

flint builds on Linux or WSL. On Debian or Ubuntu:

```sh
sudo apt install build-essential clang lld nasm xorriso git python3 python3-pil console-setup-linux qemu-system-x86 ovmf
make
```

The first `make` downloads the Limine v9 binary release into `limine/`. The result is
`flint.iso`, a hybrid image that boots from CD or USB on BIOS and UEFI machines.

## Running

```sh
make run
make run-uefi
```

On Windows with QEMU installed and the ISO built through WSL:

```powershell
& "C:\Program Files\qemu\qemu-system-x86_64.exe" -M q35 -m 512M -nic user,model=e1000 -cdrom flint.iso -serial stdio
```

Click inside the QEMU window to give the mouse to flint. Ctrl+Alt+G gives it back.

## Using the desktop

Type in the terminal window:

```
help                 list commands
fetch                system info with the flint logo
web info.cern.ch     load a web page and render it as text
web -r example.com   print the raw HTTP response
net                  show the address DHCP assigned
ls, cat, write, rm   work with files
ps                   list processes
hello                run a background program that prints every half second
crash                run a program that faults, to see the kernel survive it
```

Click a file in the files window to open it, or a program to run it. Drag windows by their
title bars, close them with the red button, and bring them back from the taskbar.

## Layout

```
kernel/    kernel sources and the NASM interrupt stubs
common/    string, formatting and drawing code shared by kernel and userspace
include/   headers shared by kernel and userspace, including the syscall ABI
user/      userspace runtime, desktop, shell, terminal and programs
rootfs/    files copied into the initrd
tools/     build-time generator for the font, logo images and ASCII logo
assets/    the flint logo
```

## Tested

Everything below was run in QEMU 11.1 (`-M q35 -m 512M -nic user,model=e1000`):

- boots with SeaBIOS and with OVMF (UEFI)
- the boot splash shows the logo and the kernel log, then the desktop starts
- keyboard input, every shell command listed above, and window dragging, closing and
  reopening with the mouse
- several processes running together, sleeping and exiting, and a faulting process being
  killed while the desktop keeps running
- DHCP, DNS and HTTP downloads of example.com, info.cern.ch, neverssl.com and
  textfiles.com, including two downloads running at the same time

## Limits

- flint has not been tested on real hardware.
- There is no TLS, so `web` only speaks plain HTTP. HTTPS URLs are retried over HTTP.
- The only network card supported is the e1000 that QEMU emulates with `model=e1000`. It is
  polled from the timer interrupt instead of using its own interrupt.
- Files live in memory, have flat names, and are lost on reboot.
- One CPU core only. Userspace is built without SSE because the kernel does not save FPU
  state.
- In headless QEMU runs the very first mouse packet after boot is dropped. Later movement
  is exact.

## License

MIT, see [LICENSE](LICENSE).
