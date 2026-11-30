"""Write one importable Blackout archive from the explicit build inputs."""
import os
from pathlib import Path
import sys
import tempfile
from zipfile import ZIP_DEFLATED, ZIP_STORED, ZipFile

output = Path(sys.argv[1]).resolve()
with tempfile.NamedTemporaryFile(dir=output.parent, delete=False) as staging:
    temporary = Path(staging.name)
try:
    with ZipFile(temporary, "w", allowZip64=True) as archive:
        for name in sys.argv[2:]:
            path = Path(name)
            compression = ZIP_STORED if path.suffix.lower() in {".bmod", ".mp4"} else ZIP_DEFLATED
            archive.write(path, path.as_posix(), compress_type=compression)
    os.replace(temporary, output)
finally:
    temporary.unlink(missing_ok=True)
