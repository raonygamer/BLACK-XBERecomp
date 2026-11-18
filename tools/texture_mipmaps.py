"""Complete single-level DXT5 replacements without recompressing their top level."""
from io import BytesIO
from pathlib import Path
import os
import struct
import tempfile


def complete_mipmaps(path: Path) -> bool:
    with path.open('rb') as stream:
        header = bytearray(stream.read(128))
        if len(header) != 128 or header[:4] != b'DDS ' or header[84:88] != b'DXT5':
            return False
        height, width = struct.unpack_from('<II', header, 12)
        flags = struct.unpack_from('<I', header, 8)[0]
        count = struct.unpack_from('<I', header, 28)[0] if flags & 0x20000 else 1
        if count > 1 or max(width, height) <= 1:
            return False
        top_size = ((width + 3) // 4) * ((height + 3) // 4) * 16
        top = stream.read(top_size)
        if len(top) != top_size:
            raise ValueError(f'Truncated DDS: {path}')
    from PIL import Image
    with Image.open(BytesIO(header + top)) as image:
        level = image.convert('RGBA')
    levels = [top]
    while width > 1 or height > 1:
        width, height = max(1, width // 2), max(1, height // 2)
        # Filter channels separately: preserve the pack's straight RGB and alpha.
        level = Image.merge('RGBA', tuple(channel.resize((width, height), Image.Resampling.BOX)
                                         for channel in level.split()))
        padded = Image.new('RGBA', (max(4, width), max(4, height)))
        padded.paste(level)
        # BC blocks at the tail of the chain still contain 4x4 texels.
        if width < 4 or height < 4:
            for y in range(padded.height):
                for x in range(padded.width):
                    padded.putpixel((x, y), level.getpixel((min(x, width-1), min(y, height-1))))
        output = BytesIO()
        padded.save(output, format='DDS', pixel_format='DXT5')
        levels.append(output.getvalue()[128:])
    struct.pack_into('<I', header, 8, flags | 0x20000)
    struct.pack_into('<I', header, 28, len(levels))
    caps = struct.unpack_from('<I', header, 108)[0]
    struct.pack_into('<I', header, 108, caps | 0x8 | 0x400000)
    # Replace the installed path, never the source of an installed symlink.
    temporary = None
    try:
        with tempfile.NamedTemporaryFile(dir=path.parent, delete=False) as stream:
            temporary = Path(stream.name)
            stream.write(header)
            for data in levels:
                stream.write(data)
        os.replace(temporary, path)
    finally:
        if temporary is not None:
            temporary.unlink(missing_ok=True)
    return True


if __name__ == '__main__':
    import argparse
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('directory', type=Path, help='Installed replacement directory (requires Pillow 11.2+)')
    args = parser.parse_args()
    repaired = sum(complete_mipmaps(path) for path in sorted(args.directory.glob('*.dds')))
    print(f'Added mipmaps to {repaired} DDS textures.')
