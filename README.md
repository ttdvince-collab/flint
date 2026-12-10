<p align="center"><img src="docs/boot.png" width="640" alt="flint boot screen"></p>

# flint

flint is a small x86_64 kernel written in C with a little NASM. It boots through
[Limine](https://github.com/limine-bootloader/limine), draws its own graphics on the
framebuffer, runs programs in ring 3 with separate address spaces, talks to the internet
through its own TCP/IP stack, browses real HTTPS websites, and hosts a graphical desktop that
runs as an ordinary user process.

<p align="center"><img src="docs/browser.png" width="800" alt="flint browser showing the Wikipedia cat article with images over HTTPS"></p>
<p align="center"><img src="docs/desktop.png" width="800" alt="flint desktop running fetch"></p>

flint is not built on Linux or any other kernel. Once it boots, every driver, the scheduler,
memory management, the network stack and the desktop are flint's own code. Linux is only
the build machine that runs the compiler, the way a workshop is not part of the table built
in it. Two outside projects end up inside the image, both fetched by `make` and neither of
them a kernel: the Limine bootloader, the BearSSL library that the browser uses for TLS, and
stb_image, a public domain decoder the browser uses for PNG, JPEG, GIF and BMP images.

## What it does

| Area | Details |
| --- | --- |
| Boot | Limine protocol (BIOS and UEFI), 32-bit framebuffer, boot splash with the flint logo, serial log on COM1 |
| CPU | GDT with TSS and a double-fault IST stack, IDT with 256 NASM stubs, remapped 8259 PIC, 1000 Hz PIT |
| Memory | bitmap physical allocator built from the Limine memory map, 4-level paging with one address space per process, first-fit kernel heap |
| Input | PS/2 keyboard and mouse with scroll wheel, and USB keyboards and mice through an xHCI driver (boot protocol, key repeat, hot-plug) |
| Hardware | PCI bus scan, ACPI tables for power off and reset, `lsdev` lists every PCI and USB device found |
| Clock | CMOS real-time clock for the date, PIT for uptime, an entropy pool fed by RDRAND when present and by interrupt timing |
| Processes | ELF64 loader, preemptive round-robin scheduler, ring 3 with per-process kernel stacks, sleep, wait, exit, command-line arguments, faulting processes are killed without stopping the kernel |
| Syscalls | `int 0x80`: files, processes, clock, randomness, memory, framebuffer, input, console, system info, DNS, TCP and app windows |
| Filesystem | in-memory filesystem loaded from a USTAR initrd; files can be created, written, read, listed and deleted while running |
| Network | Intel e1000 and e1000e family (82540 through I219), Realtek RTL8111/8168/8169, Ethernet, ARP, IPv4, UDP, DHCP client, DNS resolver, TCP client with retransmission |
| Web | HTTP/1.1 and HTTPS (TLS 1.2 through BearSSL, certificates checked against the Mozilla roots), kept-alive connections, gzip, redirects, chunked transfers, GET and POST forms, an HTML layout engine with links, headings, lists, code, tables, PNG/JPEG/GIF/BMP images, and the `display:none` rules from a page's stylesheets |
| Desktop | userspace compositor with draggable windows, windows owned by other processes, taskbar, uptime clock, mouse cursor, a terminal with ANSI colors, a file browser and an about window |
| Programs | `browser` (a windowed web browser), `web` (fetch a page into the terminal), `fetch` (system info next to an ASCII flint logo), `hello`, `crash` |

## Building

flint builds on Linux or WSL. On Debian or Ubuntu:

```sh
sudo apt install build-essential clang lld nasm xorriso git curl python3 python3-pil console-setup-linux ca-certificates qemu-system-x86 ovmf
make
```

The first `make` downloads the Limine v9 binary release into `limine/`, BearSSL v0.6 into
`bearssl/` and a pinned stb_image into `stb/`, builds BearSSL for flint, and turns the system's CA bundle into the browser's
list of trusted root certificates. The result is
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
browser              open the web browser, also on the taskbar as "+ browser"
browser news.ycombinator.com   open the browser at an address
fetch                system info with the flint logo
web en.wikipedia.org/wiki/Linux   load a page into the terminal as text
web -r example.com   print the raw HTTP response
web -d q=flint html.duckduckgo.com/html/   send a form with POST
net                  show the network card and the address DHCP assigned
lsdev                list the PCI and USB devices flint found
reboot, shutdown     restart or power off the machine
ls, cat, write, rm   work with files
ps                   list processes
hello                run a background program that prints every half second
crash                run a program that faults, to see the kernel survive it
```

Click a file in the files window to open it, or a program to run it. Drag windows by their
title bars, close them with the red button, and bring them back from the taskbar.

In the browser, click the address bar or press `/` to type an address, and press Enter.
Click links and linked images to follow them. Click a text box to type in it, Tab moves to the
next box, Enter submits the form. Checkboxes, radio buttons and submit buttons work by
clicking. The start page has a Wikipedia and a DuckDuckGo search box. The mouse wheel, arrows,
Page Up, Page Down, Home, End and space scroll. Backspace goes back.

## Running on a real PC

Write `flint.iso` to a USB stick with `dd` on Linux or Rufus in DD mode on Windows, then boot
from it. Turn off Secure Boot, since Limine is not signed. flint needs a 32-bit framebuffer,
which every UEFI firmware and nearly every BIOS gives. For input it uses USB keyboards and
mice plugged into ports on the computer, or PS/2. For the network it needs a wired Intel or
Realtek card from the list above.

## Layout

```
kernel/    kernel sources and the NASM interrupt stubs
common/    string, formatting and drawing code shared by kernel and userspace
include/   headers shared by kernel and userspace, including the syscall ABI
user/      userspace runtime, desktop, shell, terminal, web stack, browser and programs
rootfs/    files copied into the initrd
tools/     build-time generator for the font, logo images and ASCII logo
assets/    the flint logo
```

## Tested

Everything below was run in QEMU 11.1 (`-M q35 -m 512M`):

- boots with SeaBIOS and with OVMF (UEFI)
- the boot splash shows the logo and the kernel log, then the desktop starts
- keyboard input, every shell command listed above, and window dragging, closing and
  reopening with the mouse
- a USB keyboard and a USB mouse on QEMU's xHCI controller with the PS/2 controller switched
  off (`-machine i8042=off -device qemu-xhci -device usb-kbd -device usb-mouse`), including
  unplugging the keyboard and plugging a new one in while running
- `shutdown` powering QEMU off through ACPI with SeaBIOS, and `reboot` resetting it with OVMF
- networking on both `model=e1000` and `model=e1000e`
- several processes running together, sleeping and exiting, and a faulting process being
  killed while the desktop keeps running
- DHCP, DNS and HTTP downloads of example.com, info.cern.ch, neverssl.com and
  textfiles.com, including two downloads running at the same time
- HTTPS pages from Wikipedia (the Linux and Cat articles with 34 and 50 images), Hacker
  News, NPR text, GitHub and example.com, in both the browser and `web`
- the Wikipedia search box on the start page (GET), DuckDuckGo search (POST, gzip), and a
  POST to httpbin.org/post echoing the form back
- certificate checks rejecting expired.badssl.com, wrong.host.badssl.com and
  untrusted-root.badssl.com
- following links by clicking, scrolling with keys and the wheel, and closing the browser
  window

Not tested: any real computer, the Realtek driver and the Intel I217/I218/I219 IDs (QEMU
emulates neither), USB hubs, and machines with more than one xHCI controller.

## Limits

- flint has not been tested on real hardware yet. The drivers follow the specifications and
  work in QEMU, but real machines differ.
- USB devices behind a hub are listed by `lsdev` as unsupported. Plug the keyboard and mouse
  straight into the computer. USB storage, audio and Wi-Fi have no drivers.
- Disks are not used. flint runs from memory and files are lost on reboot.
- The browser does not run JavaScript. CSS is used only to hide what a page hides: colors,
  fonts, layout and positioning are not applied, and only plain tag, class, id and
  descendant selectors are understood. Pages that build themselves with JavaScript show
  little. SVG and WebP images are not shown.
- Images load one after another after the text appears, so the window does not respond to
  input during each image download.
- TLS is version 1.2 through BearSSL. Sites that only accept TLS 1.3 will not load.
- Characters outside Latin-1 show as `?` because the font only has those glyphs.
- The clock reads the CMOS RTC as UTC. A machine whose RTC is set to local time will see
  certificate dates shifted by that offset.
- Without RDRAND, TLS randomness comes from interrupt timing only, which is weaker. Start
  QEMU with `-cpu max` to give flint RDRAND.
- Network cards and USB controllers are polled from the timer interrupt instead of using
  their own interrupts.
- One CPU core only. Userspace is built without SSE because the kernel does not save FPU
  state.
- In headless QEMU runs the very first PS/2 mouse packet after boot is dropped. Later
  movement is exact.

## License

MIT, see [LICENSE](LICENSE).
