#!/usr/bin/env python3
"""Gives KDE's apps the plain names people know from other systems.

The original files stay untouched; renamed copies go to /usr/local/share, which
the desktop reads first. The real name stays searchable ("dolphin" finds Files).

usage: friendly-names.py ROOTFS
"""
import pathlib, re, sys
root = pathlib.Path(sys.argv[1])
APPS = {  # file: (English, Spanish, icon or None)
    "org.kde.dolphin": ("Files", "Archivos", "windi-files"),
    "org.kde.discover": ("App Store", "Tienda de apps", "windi-store"),
    "systemsettings": ("Settings", "Configuración", "windi-settings"),
    "org.kde.kwrite": ("Text Editor", "Editor de texto", "windi-notes"),
    "org.kde.kcalc": ("Calculator", "Calculadora", "windi-calculator"),
    "org.kde.spectacle": ("Screenshot", "Captura de pantalla", "windi-screenshot"),
    "org.kde.gwenview": ("Photos", "Fotos", "windi-photos"),
    "org.kde.haruna": ("Media Player", "Reproductor multimedia", "windi-player"),
    "org.kde.konsole": ("Terminal", "Terminal", "windi-terminal"),
    "org.kde.plasma-systemmonitor": ("Task Manager", "Administrador de tareas", "windi-tasks"),
    "org.kde.kdeconnect.app": ("Phone Link", "Enlace al teléfono", "windi-phone"),
    "org.kde.ark": ("Zip Files", "Archivos comprimidos", "windi-zip"),
    "org.kde.plasma.emojier": ("Emoji", "Emojis", "windi-emoji"),
    "org.kde.falkon": ("Web Browser", "Navegador web", None),
}
# still there for the programs that open them, but not in the Start menu
HIDDEN = ["org.kde.kinfocenter", "org.kde.kdeconnect.sms", "org.kde.kdeconnect.nonplasma", "org.kde.bluedevilwizard", "org.kde.bluedevilsendfile", "kdesystemsettings", "org.kde.kate"]
out = root / "usr/local/share/applications"; out.mkdir(parents=True, exist_ok=True)
for app, (en, es, icon) in APPS.items():
    src = root / f"usr/share/applications/{app}.desktop"
    if not src.exists():
        if app != "org.kde.falkon": print(f"    note: {app}.desktop not found, skipped")  # Falkon is only there in builds without Firefox
        continue
    head, sep, rest = src.read_text().partition("\n[Desktop Action")
    real = re.search(r"^Name=(.*)$", head, re.M).group(1)
    head = re.sub(r"^Name\[.*\n", "", head, flags=re.M)
    head = re.sub(r"^Name=.*$", f"Name={en}\nName[es]={es}", head, count=1, flags=re.M)
    head = re.sub(r"^Keywords\[.*\n", "", head, flags=re.M)
    if re.search(r"^Keywords=", head, re.M): head = re.sub(r"^Keywords=", f"Keywords={real};", head, count=1, flags=re.M)
    else: head = head.rstrip("\n") + f"\nKeywords={real};\n"
    if icon: head = re.sub(r"^Icon=.*$", f"Icon={icon}", head, count=1, flags=re.M)
    (out / src.name).write_text(head + sep + rest)
for app in HIDDEN:
    src = root / f"usr/share/applications/{app}.desktop"
    if not src.exists(): continue
    head, sep, rest = src.read_text().partition("\n[Desktop Action")
    head = re.sub(r"^NoDisplay=.*\n", "", head, flags=re.M).rstrip("\n") + "\nNoDisplay=true\n"
    (out / src.name).write_text(head + sep + rest)
