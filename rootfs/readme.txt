welcome to flint.

flint is a small x86_64 kernel written in c. it boots with limine,
draws to the framebuffer, runs programs in ring 3 with their own
address spaces, and hosts this desktop as a normal user process.

try these in the terminal:
  fetch          system info with the flint logo
  browser        open the web browser
  web en.wikipedia.org/wiki/Linux   load a page over https into the terminal
  net            show the network card and the address dhcp gave it
  lsdev          list pci and usb devices flint found
  hello          a background program that prints every half second
  ls             list files
  write note.txt anything you like
  cat note.txt
  cp note.txt disk/note.txt   keep a file on a FAT32 volume labeled FLINT
  ps             list processes
  reboot         restart the machine
  shutdown       power the machine off
