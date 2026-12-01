"""Package the host, first-launch compiler and bundled modules from a fresh install."""
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
from zipfile import ZIP_DEFLATED, ZipFile


def package(cmake, build, output, d3dcompiler, crt):
    with tempfile.TemporaryDirectory(dir=output.parent) as work:
        stage = Path(work) / "release"
        (stage / "assets").mkdir(parents=True)
        (stage / "mods").mkdir()
        for component in ("BlackoutCompiler", "BlackoutPackages"):
            subprocess.run([cmake, "--install", build, "--config", "Release",
                            "--component", component, "--prefix", stage], check=True)
        shutil.copyfile(d3dcompiler, stage / "d3dcompiler_47.dll")
        for name in ("msvcp140.dll", "vcruntime140.dll", "vcruntime140_1.dll"):
            shutil.copyfile(crt / name, stage / name)
            shutil.copyfile(crt / name, stage / "compiler" / name)
        archive = Path(work) / output.name
        with ZipFile(archive, "w", compression=ZIP_DEFLATED) as bundle:
            for entry in sorted(stage.rglob("*")):
                bundle.write(entry, entry.relative_to(stage).as_posix())
        os.replace(archive, output)


if __name__ == "__main__":
    cmake, build, output = sys.argv[1:]
    package(cmake, build, Path(output).resolve(), Path(os.environ["D3DCOMPILER"]),
            Path(os.environ["VCRUNTIME"]))
