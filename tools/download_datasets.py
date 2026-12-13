"""Fetch public recordings and verify both downloads and cached copies."""

import argparse
import hashlib
import shutil
import tempfile
from http.client import HTTPException
from pathlib import Path
from urllib.parse import urlsplit
from urllib.request import urlopen

import tomllib

ROOT = Path(__file__).resolve().parents[1]
CACHE = ROOT / ".cache" / "datasets"


def sha256(path: Path) -> str:
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def fetch(directory: Path, url: str, expected: str) -> None:
    path = directory / Path(urlsplit(url).path).name
    if path.is_file() and sha256(path) == expected:
        print(f"Verified {path}")
        return

    print(f"Downloading {url}", flush=True)
    directory.mkdir(parents=True, exist_ok=True)
    # Stage on the same filesystem so only verified files reach the cache.
    with tempfile.TemporaryDirectory(dir=directory) as tmp:
        staged = Path(tmp) / path.name
        with urlopen(url, timeout=60) as response, staged.open("wb") as output:
            shutil.copyfileobj(response, output)
        actual = sha256(staged)
        if actual != expected:
            raise ValueError(f"SHA-256 mismatch: expected {expected}, got {actual}")
        staged.replace(path)
    print(f"Verified {path}")


def main() -> None:
    with (ROOT / "assets" / "datasets.toml").open("rb") as stream:
        datasets = tomllib.load(stream)
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "datasets", nargs="*", help=f"Defaults to all of {', '.join(datasets)}"
    )
    args = parser.parse_args()
    for name in args.datasets:
        if name not in datasets:
            parser.error(f"unknown dataset {name!r}, choose from {', '.join(datasets)}")
    for name in args.datasets or datasets:
        for entry in datasets[name]:
            try:
                fetch(CACHE / name, entry["url"], entry["sha256"])
            except (OSError, HTTPException, ValueError) as error:
                parser.exit(1, f"Failed to fetch {entry['url']}: {error}\n")


if __name__ == "__main__":
    main()
