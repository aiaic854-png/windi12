#!/usr/bin/env python3
"""Draws the profile pictures people can choose from in Settings > Users.

usage: make-avatars.py FOLDER
"""
import pathlib, re, subprocess, sys
here = pathlib.Path(__file__).resolve().parent; out = pathlib.Path(sys.argv[1]); out.mkdir(parents=True, exist_ok=True)
PICTURES = [("Cat", "cat-fill", "#ffb25c", "#f0496a"), ("Dog", "dog-fill", "#8a9bff", "#4a3fe0"), ("Bird", "bird-fill", "#59d6ff", "#2a55ea"), ("Fish", "fish-fill", "#4fe0cc", "#0a7f9c"),
            ("Butterfly", "butterfly-fill", "#d09bff", "#7a2ff0"), ("Rabbit", "rabbit-fill", "#ff9fc8", "#e0389a"), ("Flower", "flower-lotus-fill", "#ff8fc0", "#b03cf0"), ("Tree", "tree-evergreen-fill", "#7fe08a", "#0f8f6f"),
            ("Planet", "planet-fill", "#6a7bff", "#1c1f5c"), ("Rocket", "rocket-launch-fill", "#ff8a80", "#c0286a"), ("Sun", "sun-fill", "#ffd75e", "#f5823f"), ("Moon", "moon-stars-fill", "#5b6cc8", "#141a3c"),
            ("Mountains", "mountains-fill", "#7cc0ff", "#2f5fd0"), ("Lightning", "lightning-fill", "#ffd23f", "#f0692a"), ("Heart", "heart-fill", "#ff7a8a", "#d1245a"), ("Game", "game-controller-fill", "#b08bff", "#5a2fe0"),
            ("Music", "music-notes-fill", "#58e0c0", "#1a78d8"), ("Guitar", "guitar-fill", "#ffb25c", "#c0482a"), ("Ball", "soccer-ball-fill", "#6be08a", "#0f8f55"), ("Coffee", "coffee-fill", "#d6a878", "#7a4a2a")]
for name, glyph, c1, c2 in PICTURES:
    d = " ".join(re.findall(r'<path[^>]* d="([^"]+)"', (here / "glyphs" / f"{glyph}.svg").read_text()))
    svg = (f'<svg xmlns="http://www.w3.org/2000/svg" width="320" height="320" viewBox="0 0 320 320"><defs><linearGradient id="b" x1="0" y1="0" x2="1" y2="1"><stop offset="0" stop-color="{c1}"/><stop offset="1" stop-color="{c2}"/></linearGradient>'
           '<radialGradient id="h" cx=".25" cy=".1" r=".9"><stop offset="0" stop-color="#fff" stop-opacity=".38"/><stop offset="1" stop-color="#fff" stop-opacity="0"/></radialGradient></defs>'
           '<rect width="320" height="320" fill="url(#b)"/><rect width="320" height="320" fill="url(#h)"/>'
           f'<path d="{d}" transform="translate(74 78) scale(.672)" fill="#0b1440" fill-opacity=".22"/><path d="{d}" transform="translate(74 73) scale(.672)" fill="#fff"/></svg>')
    subprocess.run(["rsvg-convert", "-o", str(out / f"{name}.png")], input=svg.encode(), check=True)
