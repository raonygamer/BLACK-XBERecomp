"""Write one importable Blackout archive from the explicit build inputs."""
import os
from pathlib import Path
import sys
import tempfile
import zipfile
from zipfile import ZIP_DEFLATED, ZIP_STORED, ZipFile

# ZIP32 offsets are unsigned. Keep ordinary archives below 4 GiB compatible
# with the native miniz importer, and use ZIP64 above the format limit.
zipfile.ZIP64_LIMIT = (1 << 32) - 2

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
