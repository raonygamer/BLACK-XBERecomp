#!/usr/bin/env python3
"""Install the mapped BLACK HD Reimagined images for this Xbox recompilation."""
import argparse
from pathlib import Path
import re
import shutil

from texture_mipmaps import complete_mipmaps


def install(pack: Path, game: Path, symlink: bool = False) -> tuple[int, int]:
    try:
        from PIL import Image  # DDS mip generation requires Pillow 11.2 or newer.
    except ImportError as error:
        raise ValueError('Install Pillow first: python -m pip install "Pillow>=11.2"') from error
    project = Path(__file__).resolve().parents[1]
    mapping = project / 'textures' / 'black-hd-reimagined.map'
    files = {}
    for path in sorted(pack.rglob('*')):
        if path.is_file() and path.suffix.lower() in ('.dds', '.png'):
            key = path.name.lower()
            if key in files:
                raise ValueError(f'Duplicate pack filename: {path.name}')
            files[key] = path.resolve()
    if not files:
        raise ValueError(f'No DDS or PNG images found in {pack}')
    entries = []
    missing = 0
    for line in mapping.read_text().splitlines():
        if not line.strip() or line.startswith('#'):
            continue
        key, width, height, fmt, name = line.split()
        if not re.fullmatch(r'[0-9a-f]{16}', key) or Path(name).name != name:
            raise ValueError(f'Invalid map entry: {line}')
        source = files.get(name.lower())
        if source is None:
            missing += 1
            continue
        entries.append((line, source, f'hd_{key}{source.suffix.lower()}'))
    if not entries:
        raise ValueError('None of the mapped images are present in this pack')
    destination = game / 'textures' / 'replacement'
    destination.mkdir(parents=True, exist_ok=True)
    # Preflight before copying: do not overwrite a user's existing replacements.
    for _, source, name in entries:
        target = destination / name
        if target.exists() or target.is_symlink():
            if target.is_symlink() and target.resolve() == source:
                continue
            raise FileExistsError(f'Replacement already exists: {target}')
    for _, source, name in entries:
        target = destination / name
        if target.is_symlink():
            complete_mipmaps(target)
            continue
        if symlink:
            target.symlink_to(source)
        else:
            shutil.copy2(source, target)
        complete_mipmaps(target)
    (destination / 'black-hd-reimagined.map').write_text(
        '# Mapping by portingpete; see portingpete-LICENSE.txt. Images by HD REIMAGINED.\n'
        + '\n'.join(line for line, _, _ in entries) + '\n')
    shutil.copy2(project / 'textures' / 'portingpete-LICENSE.txt', destination)
    return len(entries), missing


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--pack', type=Path, required=True, help='Extracted HD Reimagined folder')
    parser.add_argument('--game', type=Path, required=True, help='Folder containing BLACK.exe')
    parser.add_argument('--symlink', action='store_true', help='Link images instead of copying (pack must remain in place)')
    args = parser.parse_args()
    if not (args.game / 'BLACK.exe').is_file():
        parser.error('--game must contain BLACK.exe')
    try:
        installed, missing = install(args.pack, args.game, args.symlink)
    except (OSError, ValueError) as error:
        parser.exit(1, f'{error}\n')
    print(f'Installed {installed} mappings; {missing} missing images. Enable Texture Replacement in the graphics menu.')


if __name__ == '__main__':
    main()
