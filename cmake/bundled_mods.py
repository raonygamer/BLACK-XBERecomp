"""Expand the release package selection using the manifests of buildable modules."""
import argparse
import json
from pathlib import Path


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--select", nargs="*", required=True)
    parser.add_argument("--manifests", nargs="+", type=Path, required=True)
    args = parser.parse_args()
    packages = {}
    for path in args.manifests:
        if not (path.parent / "CMakeLists.txt").is_file():
            continue
        manifest = json.loads(path.read_text(encoding="utf-8"))
        for name in {manifest["id"], manifest.get("uuid", manifest["id"])}:
            if name in packages:
                parser.error(f"Ambiguous package identity {name}")
            packages[name] = (path.parent.name, manifest)
    chosen = set()
    pending = list(args.select)
    while pending:
        name = pending.pop()
        if name not in packages:
            parser.error(f"Bundled package or required dependency {name} has no build target")
        directory, mod = packages[name]
        if directory in chosen:
            continue
        chosen.add(directory)
        for dependency in mod.get("dependencies", []):
            if not dependency.get("optional", False):
                pending.append(dependency.get("uuid") or dependency["id"])
    print(";".join(sorted(chosen)))


if __name__ == "__main__":
    main()
