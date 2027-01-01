<p align="center"><img src="docs/boot.png" width="640" alt="flint boot screen"></p>

# flint

flint is an operating system made by vinbid. It is a small x86_64 kernel written in C with a little NASM. It boots through
[Limine](https://github.com/limine-bootloader/limine), draws its own graphics on the
framebuffer, runs programs in ring 3 with separate address spaces, talks to the internet
through its own TCP/IP stack, browses real HTTPS websites, and hosts a graphical desktop that
runs as an ordinary user process.

> **About AI:** the text that explains flint, like this README, was written with AI. The kernel
> itself was not: everything up to 1.0 Dev 2 was written by us, in chunks, over months. 1.0 Dev 3 is
> the first build where AI helped with code: the bug fixes, tests and TLS 1.3 listed below.

> **Updates will take longer from now on.** flint was built in chunks, and we have run out of
> finished chunks to release, so new versions will come out more slowly.

<p align="center"><img src="docs/login.png" width="800" alt="flint account setup screen over the star wallpaper"></p>
<p align="center"><img src="docs/browser.png" width="800" alt="flint browser showing Google"></p>
<p align="center"><img src="docs/desktop.png" width="800" alt="flint settings app with the account page"></p>

flint is not built on Linux or any other kernel. Once it boots, every driver, the scheduler,
memory management, the network stack and the desktop are flint's own code. Linux is only
the build machine that runs the compiler, the way a workshop is not part of the table built
in it. A few outside projects end up inside the image, all fetched by `make` and none of them
a kernel: the Limine bootloader, the BearSSL library that the browser uses for TLS, stb_image
for PNG, JPEG, GIF and BMP, nanosvg for SVG, libwebp's decoder for WebP and the QuickJS
JavaScript engine. All the icons
were drawn for flint in Photopea (`assets/dock/` and `assets/icons/`). The Inter and JetBrains Mono fonts are turned
into bitmaps at build time.

## The big one: flint 1.0

1.0 is the biggest flint update so far and took months of work. It is still a development build.

New in 1.0 Dev 1 and Dev 2: a taskbar and start menu, new setup screens, new app icons, a logo
changer, vinbid accounts and the dunes wallpaper.

New in 1.0 Dev 3:

- **App Maker**, an app for making apps inside flint, in JavaScript.
- **.fli apps**: one file that installs an app, like an `.ipa` or `.apk`.
- **Stay logged in** with a vinbid account after a restart, until you lock the screen or log out.
- **Scrolling Wi-Fi list** in setup and Settings, so every network can be picked, with the wheel, the
  scroll bar or the arrow keys. In setup it no longer covers the buttons.
- **TLS 1.3** in the browser, with X25519 and P-256, ChaCha20-Poly1305 and AES-GCM. Sites that only
  have TLS 1.2 still work, and flint refuses a connection that something on the way tried to weaken.
- **Lost files fixed.** Once a FLINT disk held more than about 42 files with long names, newer ones
  were gone after a restart. They are kept now, and files hidden by the old bug show up again.
- Files a program left open are saved when it exits.
- A crash inside the kernel shows the panic screen instead of freezing the computer.
- Programs can no longer write over kernel memory through the screen and window calls, crash the
  kernel with a broken program file, take over other people's files, or plant a fake update.
- Safer networking: random DNS and TCP numbers, fake DNS answers and connection resets are ignored,
  and uploads no longer get stuck when the other side is busy.
- Stronger random numbers, made with ChaCha20.
- `make test` checks the kernel code without booting it.

## What it does

| Area | Details |
| --- | --- |
| Boot | Limine protocol (BIOS and UEFI), 32-bit framebuffer, boot splash with the flint logo, serial log on COM1 |
| CPU | GDT with a TSS and double-fault IST stack per core, IDT with 256 NASM stubs, remapped 8259 PIC, 1000 Hz PIT, multi-core: up to 16 cores started through Limine, each with its own local APIC timer; the scheduler, windows, framebuffer, kernel heap and page allocator each have their own lock, and graphics, sleep, yield and memory system calls run on several cores at once |
| Memory | bitmap physical allocator built from the Limine memory map, 4-level paging with one address space per process, first-fit kernel heap |
| Input | PS/2 keyboard and mouse with scroll wheel, and USB keyboards and mice through an xHCI driver, also behind USB 2 hubs (boot protocol, key repeat, hot-plug on the computer's own ports) |
| Storage | SATA (AHCI), NVMe and USB sticks (bulk-only mass storage), MBR and GPT partition tables, a FAT32 driver that reads and writes long file names |
| Hardware | PCI bus scan, ACPI tables for power off and reset, `lsdev` lists every PCI and USB device found |
| Clock | CMOS real-time clock for the date, PIT for uptime, an entropy pool fed by RDRAND when present and by interrupt timing |
| Processes | ELF64 loader, preemptive round-robin scheduler that runs programs on every core at once (`ps` shows each process's core), ring 3 with per-process kernel stacks and saved FPU/SSE state, sleep, wait, exit, command-line arguments, faulting processes are killed without stopping the kernel |
| Syscalls | `int 0x80`: files, processes, clock, randomness, memory, framebuffer, input, console, system info, DNS, TCP and app windows |
| Filesystem | in-memory filesystem loaded from a USTAR initrd, plus `disk/` for files on a FAT32 volume labeled FLINT: they load at boot and are written back when a program closes them |
| Sound | Intel High Definition Audio controllers (the codec path is set up from its widget graph), 44.1 kHz stereo 16-bit output, and a Music app that plays WAV files |
| Wi-Fi | Settings > Network and first-run setup show the connection, the Wi-Fi chip, a network list and a password box; Intel 7000, 8000 and 9000 families, AX200, AX201, AX210 and AX211: scanning, WPA2 networks and saved networks that join at boot |
| Network | Intel e1000 and e1000e family (82540 through I219), Realtek RTL8111/8168/8169, USB phone tethering (CDC NCM, CDC ECM and RNDIS, plugged in at boot or later), Ethernet, ARP, IPv4, UDP, DHCP client, DNS resolver, TCP client with retransmission |
| Web | HTTP/1.1 and HTTPS (TLS 1.3, and TLS 1.2 through BearSSL, certificates checked against the Mozilla roots), kept-alive connections, gzip, redirects, chunked transfers, GET and POST forms, an HTML layout engine with proportional fonts, links, headings, lists, code, tables, PNG/JPEG/GIF/BMP/SVG/WebP images including inline SVG, and a CSS engine with variables, `clamp()`, `vw` units, modern media queries such as `(width>=1012px)`, colors, gradients, font sizes and weights, alignment, margins, padding, centered page widths, borders, side-by-side flex and grid columns (`grid-template-columns`, `grid-column`, named `grid-template-areas`), closed `<details>` menus and visually hidden elements |
| JavaScript | QuickJS (ES2023 with classes, async/await, BigInt, regular expressions, Proxy) running page scripts: inline and external `<script>` tags, `document.write`, a document model with `getElementById`, `querySelector(All)` and CSS selectors, `createElement`, `innerHTML`, `textContent`, attributes, `classList`, `style`, `dataset`, events with bubbling (`addEventListener`, `onclick`, `DOMContentLoaded`, `load`, clicks, typing, form submit), timers, ES modules (`import`, `export`, import maps, dynamic `import()`), `requestAnimationFrame`, `fetch` and `XMLHttpRequest`, `localStorage`, `location`, `history`, `URL`, `JSON`, `atob`/`btoa` and a small `Intl`; the page redraws when scripts change it, and the `js` command runs JavaScript in the terminal |
| Desktop | userspace compositor with anti-aliased Inter and JetBrains Mono text, rounded windows with soft shadows, close, minimize and zoom buttons, a translucent menu bar with the date, network address and an account menu, a magnifying dock with macOS-style icons drawn in Photopea and launch bounce, wobbly windows that bend while you drag them, a terminal with ANSI colors and UTF-8, Files (with Home, Applications, System and Disk places), Notes (a text editor), Preview (an image viewer), Settings and About. Nothing opens by itself at startup, and moving the mouse only redraws the cursor |
| Accounts | first-run setup and a login screen, file permissions (every file has an owner and is private, shared or public; programs run as the account that started them; system files and passwords are protected; `chmod`, `whoami` and `ls` show and change them), passwords stored as salted SHA-256 (2000 rounds), several accounts, account photos from any picture in your files, renaming, changing passwords, lock screen and log out |
| Settings | General (time zone, software update, factory reset), account, users and wallpaper pages; the wallpaper and the account photo can be any picture in your files, including pictures saved from the browser |
| Programs | `browser` (a windowed web browser), `web` (fetch a page into the terminal), `fetch` (system info next to an ASCII flint logo), `hello`, `crash`, `panic` (stops the kernel on purpose to show the panic screen), `js` (run JavaScript, for example `js "[1,2,3].map(x => x * 2)"` or `js disk/test.js`) |

## Building

flint builds on Linux or WSL. On Debian or Ubuntu:

```sh
sudo apt install build-essential clang lld nasm xorriso git curl python3 python3-pil python3-fonttools fonts-inter fonts-jetbrains-mono console-setup-linux ca-certificates qemu-system-x86 ovmf
make
```

The first `make` downloads the Limine v9 binary release into `limine/`, BearSSL v0.6 into
`bearssl/`, pinned versions of stb_image into `stb/`, nanosvg into `nanosvg/` and libwebp
into `libwebp/` and QuickJS into `quickjs/`. It builds
BearSSL for flint, bakes the fonts and icons, and turns the system's CA bundle into the browser's
list of trusted root certificates. The result is
`flint.iso`, a hybrid image that boots from CD or USB on BIOS and UEFI machines.

## Running

```sh
make run
make run-uefi
```

On Windows with QEMU installed and the ISO built through WSL:

```powershell
& "C:\Program Files\qemu\qemu-system-x86_64.exe" -M q35 -cpu max -smp 4 -m 1G -nic user,model=e1000 -cdrom flint.iso -display gtk,zoom-to-fit=on
```

`zoom-to-fit=on` scales the screen to the QEMU window so nothing is cut off. Click inside the QEMU window to give the mouse to flint. Ctrl+Alt+G gives it back.

To keep files between runs, give QEMU a disk with a FAT32 volume labeled `FLINT`, and add
`-boot d` so it still starts from the CD:

```sh
truncate -s 64M disk.img && mkfs.vfat -F 32 -n FLINT disk.img
qemu-system-x86_64 -M q35 -m 512M -nic user,model=e1000 -cdrom flint.iso -boot d \
    -drive file=disk.img,if=none,id=d0,format=raw -device ide-hd,drive=d0,bus=ide.1
```

## Using the desktop

Type in the terminal window:

```
help                 list commands
browser              open the web browser, also in the dock
browser news.ycombinator.com   open the browser at an address
fetch                system info with the flint logo
web en.wikipedia.org/wiki/Linux   load a page into the terminal as text
web -r example.com   print the raw HTTP response
web -d q=flint html.duckduckgo.com/html/   send a form with POST
net                  show the network card and the address DHCP assigned
lsdev                list the PCI and USB devices flint found
reboot, shutdown     restart or power off the machine
ls, cat, write, cp, rm   work with files, for example: cp bin/fetch disk/fetch
ps                   list processes
open readme.txt      open a file in Notes, a picture in Preview, or run a program
hello                run a background program that prints every half second
crash                run a program that faults, to see the kernel survive it
js <code>            run JavaScript, or js file.js to run a file
panic                stop the kernel on purpose and show the panic screen
```

On first boot flint asks you to create an account. With a FLINT disk the account is saved and
flint shows a login screen on the next boot. Click your name in the menu bar for Settings, Lock
Screen, Log Out, Restart and Shut Down.

If you log in with a vinbid account, flint stays logged in: after a restart or shutdown it opens
your desktop without asking for the password. This needs a FLINT disk. flint remembers which account
to open, never the password. Anyone who can turn on the computer gets into your account, so use Lock
Screen or Log Out before you leave it. After either one, flint asks for the password again, even if
it is restarted. Accounts made only on flint always ask.

Setup also picks your time zone. Once the network is up flint asks ip-api.com which time zone
your connection is in (this sends your IP address to that service); you can also pick one with the
arrows, here or later in Settings > General.

Settings > General has three more parts:

- Software Update. Check lists the flint releases on GitHub, newer and older ones. Install
  downloads that release's `flint-update.tar` onto the FLINT disk, and at the next boot the kernel
  installs its apps, desktop and browser. Releases state a minimum amount of memory; on a device
  with less, flint warns that it may lag and asks you to press Install Anyway. You can go back to
  an older release the same way, or press Use the Boot Disk Version to drop the update. An update
  replaces everything except the kernel, which only changes with a new ISO.
- Factory Reset erases every account, setting and file on the FLINT disk and restarts.
- Time Zone, with Detect to ask the network again, and 24-Hour Time (clocks show 12-hour AM/PM time unless you turn it on).

Settings > App Store lists the apps in `store/apps.txt` on GitHub (a Calculator and Snake for
now). Install downloads the app from the repository onto the FLINT disk as `<name>.app`; it then
shows up in Files under Applications, and Open and Remove are in the App Store.

### .fli apps

A `.fli` is a flint app in one file, like an `.ipa` or `.apk`. Open one from Files, with
`open disk/game.fli` in the terminal, or by clicking a link to one in the browser. flint shows what
the app is called, its version, who it says made it and what it can do, and installs it only when
you press Install. It then shows up in Files under Applications. To remove it, type
`rm disk/<name>.app`.

There are two kinds:

- JavaScript apps. They only get a window, the mouse and keyboard, and a save file of their own.
  They cannot open your files or go online.
- Programs compiled for flint. They can do anything your account can, and the installer warns about
  that.

Inside, a `.fli` is a tar archive with `app.txt` (the details and a SHA-256 checksum), then `main.js`
or `program`, and an optional `icon.png`. The checksum catches damaged files. It does not prove who
made the app, so only install apps you trust. The limit is 8 MB. `make fli` packs the store apps, and
`tools/mkfli.py app.txt main.js game.fli` packs your own.

### App Maker

App Maker, in the start menu, makes apps inside flint. Pick an example or write your own JavaScript,
press Run to try it, Save to get a `.fli` you can share, and Install to add it to flint. Help lists
the commands. A whole app can be this short:

```js
let count = load("count", 0)

function draw() {
    text("Clicks: " + count, 24, 24, 28, "blue")
    button("Click me", 24, 90, 140, () => save("count", ++count))
}
```

If an app has a mistake in it, its window shows what went wrong and on which line.

The Music app (type `music`, or open a `.wav` file from Files) plays 8-bit and 16-bit WAV files
at any sample rate through an Intel HD Audio card. In
QEMU add `-audiodev dsound,id=snd -device intel-hda -device hda-duplex,audiodev=snd` on Windows.

In the browser, right-click a picture to save it to the FLINT disk. Saved pictures appear first
among the account photos in Settings > Account.

The Files sidebar switches between Home, Applications (`bin/`), System (`system/`: the kernel, the boot
configuration and the license) and Disk (`disk/`), and the mouse wheel scrolls the list. Drag a file onto the terminal to type its path at the prompt (quoted if it has spaces), like
on Linux. Click a file to open it: text opens in Notes, pictures in Preview, and
programs run. Notes saves with the Save button; save into `disk/` to keep the file. Drag windows by their
title bars. The red button closes a window, the yellow one hides it, and the green one makes a
built-in window fill the screen. The dock at the bottom opens Files, Terminal, the browser,
Notes, Settings and About flint. Icons grow under the mouse, bounce when they launch, and get a
dot under the ones that are open.

In the browser, the toolbar has back, forward, reload and home buttons. Click the address bar
or press `/` to type an address, and press Enter.
Click links and linked images to follow them. Click a text box to type in it, Tab moves to the
next box, Enter submits the form. Checkboxes, radio buttons and submit buttons work by
clicking. The start page has a Wikipedia and a DuckDuckGo search box. The mouse wheel, arrows,
Page Up, Page Down, Home, End and space scroll, also while images are still loading. Clicking
something while a page loads stops the download. Backspace goes back.

## Running on a real PC

Write `flint.iso` to a USB stick with `dd` on Linux or Rufus in DD mode on Windows, then boot
from it. Turn off Secure Boot, since Limine is not signed. flint needs a 32-bit framebuffer,
which every UEFI firmware and nearly every BIOS gives. For input it uses USB keyboards and
mice, directly or through a USB 2 hub, or PS/2. For the network it needs a wired Intel or
Realtek card from the list above.

To keep files, format a USB stick or a spare partition as FAT32 with the volume label `FLINT`
(on Windows: right-click the drive, Format, FAT32, label FLINT). flint only ever writes to a
volume with that label, so other disks and partitions are never touched. Plug USB sticks in
before booting.

### Without a USB stick (Windows and Linux laptops)

`make laptop` builds `flint-laptop.zip`. Unzip it on the laptop, open PowerShell as
administrator in that folder and run:

```powershell
powershell -ExecutionPolicy Bypass -File .\install.ps1
```

It copies Limine, the kernel and the initrd into `\EFI\limine\` on the EFI system partition
(about 16 MB) and adds a "flint" entry to the firmware boot menu with `bcdedit`. Nothing else on
the disk changes and Windows still starts by default; pick flint from the boot menu (often F12,
F9 or Esc). Turn off Secure Boot first. `uninstall.ps1` removes the entry and the files. When flint was installed this way and no FLINT volume is plugged in, it keeps accounts and files in a `flint` folder on that same EFI partition, so nothing else is needed to save them.

On Linux (tested only for syntax so far, written for UEFI distributions with GRUB such as Linux
Mint and Ubuntu), unzip it and run `sudo sh install.sh` in that folder. It copies the same files
to `/boot/efi/EFI/limine/`, adds a "flint" firmware boot entry with `efibootmgr` (placed after
your current system, so Linux still starts by default) and a "flint" entry in the GRUB menu (hold
Shift or press Esc while starting if the menu is hidden). `sudo sh uninstall.sh` removes all of
it. On a
laptop without a FLINT volume, accounts and files last until shutdown. The kit boots in QEMU from
an EFI partition laid out the same way, but it has not been tried on a real laptop yet; Wi-Fi
cards and I2C touchpads have no drivers, so plan on a USB mouse and a cable for the network.

## Layout

```
kernel/    kernel sources and the NASM interrupt stubs
common/    string, formatting and drawing code shared by kernel and userspace
include/   headers shared by kernel and userspace, including the syscall ABI
user/      userspace runtime, desktop, shell, terminal, web stack, browser and programs
rootfs/    files copied into the initrd
tests/     checks that run on the build computer (`make test`, `make test-tls`)
tools/     build-time generators for the fonts, icons, logo images and ASCII logo
assets/    the flint logo
```

## Tested

1.0 Dev 3: `make test` runs the disk, memory, permission, window and network code on the build
computer, and `make test-tls` loads real websites through the TLS 1.3 code.
`make test` also checks logging in and staying logged in over acted-out restarts. It installs good,
damaged and oversized `.fli` files, and uses App Maker and the apps it makes with scripted clicks and
keys. `tests/boot.py` starts the real ISO in QEMU and makes, installs and opens an app, loads a website,
restarts, locks the screen, walks through setup and updates from 1.0 Dev 2. GitHub runs all of this for
every push to a `dev/` branch. The Wi-Fi list was only tried with made-up networks.

Everything below was run in QEMU 11.1 (`-M q35 -m 512M`):

- boots with SeaBIOS and with OVMF (UEFI)
- the boot splash, then the desktop with the menu bar, dock, terminal and Files window
- keyboard input, every shell command listed above, window dragging, closing, hiding and
  reopening from the dock
- a USB keyboard and mouse with the PS/2 controller switched off, plugged straight in and
  behind QEMU's `usb-hub`, and unplugging the keyboard and plugging a new one in while running
- `shutdown` powering QEMU off through ACPI with SeaBIOS, and `reboot` resetting it with OVMF
- networking on both `model=e1000` and `model=e1000e`
- a FAT32 FLINT volume on SATA (in an MBR partition), on NVMe, and on a USB stick (without a
  partition table): files written by mtools show up in `disk/`, files written, copied and
  deleted in flint show up in mtools, survive a reboot, `cp` of a 300 KB file is byte for
  byte identical, and `fsck.vfat` finds no errors
- HTTPS pages from Wikipedia (the Cat article with about 50 images), Hacker News, NPR text, GitHub
  and example.com, scrolling with keys and the wheel while images load, and an SVG (Tux from
  Wikimedia)
- the Wikipedia search box on the start page (GET), DuckDuckGo search (POST, gzip), and a
  POST to httpbin.org/post echoing the form back
- certificate checks rejecting expired.badssl.com, wrong.host.badssl.com and
  untrusted-root.badssl.com
- several processes running together, and a faulting process being killed while the desktop
  keeps running
- first-run account setup, logging in after a reboot, the wrong-password message, the account
  menu, changing the wallpaper and the account photo in Settings, all saved on the FLINT disk
- Google, Hacker News, Wikipedia and the start page drawn with their own CSS colors, sizes,
  backgrounds and centering

Not tested: any real computer, the Realtek driver and the Intel I217/I218/I219 IDs (QEMU
emulates neither), USB 2 high-speed hubs with full-speed devices behind them (QEMU's hub is
full speed), and machines with more than one xHCI controller.

## Limits

- flint has not been tested on real hardware yet. The drivers follow the specifications and
  work in QEMU, but real machines differ.
- JavaScript runs, but the page model is simpler than a real browser's: there is no layout
  information for scripts (sizes and positions read as 0), no canvas, WebGL, web workers,
  WebSockets or service workers, a page loads at most 150 ES modules, mutation observers are stubs, and `Intl` only knows English. Each page gets about
  9 seconds of script time in total and 4 seconds per script, so heavy sites (news sites, big
  React apps) stop part way and show what their HTML already had. Clicks reach scripts through
  links, buttons and elements with click listeners. CSS covers colors, sizes, spacing, backgrounds and centering, but not flexbox, grid,
  floats, absolute positioning, `grid-row` placement, content-based flex sizing or web fonts. Flex
  and grid columns are placed from the CSS, so most layouts come out close to, but not exactly
  like, Chrome. Sites built entirely as JavaScript apps may still show little.
- File permissions are per file (private, shared or public) with no folders or groups, and a
  program started by an account runs as that account. Without a FLINT disk, accounts and file
  owners last until shutdown.
- Devices plugged into a hub after boot are not noticed until the hub itself is replugged.
  USB sticks must be plugged in before boot. USB audio has no driver. Wi-Fi works with Intel chips only, on open and WPA2 networks; other
  brands (Realtek, MediaTek, Qualcomm, Broadcom) are not recognized. None of the Wi-Fi code has
  run on a real chip yet. USB tethering was tested with QEMU's RNDIS device only; CDC NCM (most
  current Android phones) and CDC ECM have not been tried, and iPhones use their own protocol, which flint does not speak.
- Only the first FAT32 volume labeled FLINT is used (or, on a laptop kit install with none, the `flint` folder on the EFI partition), only that one folder, and at most 24 MB of
  it is loaded at boot (8 MB per file).
- TLS 1.3 has no session resumption, and servers that ask for a second hello (HelloRetryRequest) do not
  load.
- The fonts cover Latin, Greek and Cyrillic, with GNU Unifont for other scripts. Emoji may show as a
  replacement mark.
- The clock reads the CMOS RTC as UTC. A machine whose RTC is set to local time will see
  certificate dates shifted by that offset.
- Without RDRAND, TLS randomness comes from interrupt timing only, which is weaker. Start
  QEMU with `-cpu max` to give flint RDRAND.
- Network cards, USB controllers and disks are polled instead of using their own interrupts.
- Programs run on all cores in parallel. Graphics, sleep and memory system calls and the
  scheduler run on several cores at once, but files, networking, input and sound still share one
  big kernel lock. Device interrupts all go to the first core.
- In headless QEMU runs the very first PS/2 mouse packet after boot is dropped. Later
  movement is exact.

## Credits

- Icons: drawn for flint in Photopea; the About icon uses the flint cat logo.
- Time zone detection: [ip-api.com](https://ip-api.com) (free endpoint, no account).
- [Limine](https://github.com/limine-bootloader/limine) bootloader, BSD 2-clause.
- [BearSSL](https://bearssl.org), MIT.
- [QuickJS](https://bellard.org/quickjs/) JavaScript engine by Fabrice Bellard and Charlie Gordon, MIT.
- Intel Wi-Fi firmware from [linux-firmware](https://git.kernel.org/pub/scm/linux/kernel/git/firmware/linux-firmware.git), redistributable under Intel's license (`system/firmware/LICENCE.iwlwifi-firmware`). The Wi-Fi driver follows the hardware interface of Intel's iwlwifi driver, which is available under the BSD 3-clause license.
- [stb_image](https://github.com/nothings/stb), public domain.
- [nanosvg](https://github.com/memononen/nanosvg), zlib.
- [libwebp](https://chromium.googlesource.com/webm/libwebp), BSD 3-clause, copyright Google.
- [Inter](https://rsms.me/inter/) and [JetBrains Mono](https://www.jetbrains.com/lp/mono/) fonts, SIL Open Font License.

## License

MIT, copyright 2026 vinbid. See [LICENSE](LICENSE).
