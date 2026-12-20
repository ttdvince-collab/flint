import os
import sys
import urllib.parse
import urllib.request

ICONS = {
    "file_folder": "File folder",
    "desktop_computer": "Desktop computer",
    "globe_with_meridians": "Globe with meridians",
    "gear": "Gear",
    "memo": "Memo",
    "framed_picture": "Framed picture",
    "page_facing_up": "Page facing up",
    "package": "Package",
    "floppy_disk": "Floppy disk",
}


def main():
    folder, commit = sys.argv[1:3]
    os.makedirs(folder, exist_ok=True)
    base = f"https://raw.githubusercontent.com/microsoft/fluentui-emoji/{commit}/assets"
    for file_name, folder_name in ICONS.items():
        target = os.path.join(folder, f"{file_name}_3d.png")
        if os.path.exists(target):
            continue
        url = f"{base}/{urllib.parse.quote(folder_name)}/3D/{file_name}_3d.png"
        with urllib.request.urlopen(url) as response, open(target, "wb") as out:
            out.write(response.read())


main()
