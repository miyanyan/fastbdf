"""Export only template sources, never local environments or build caches."""
from pathlib import Path
import tomllib
import zipfile

ROOT = Path(__file__).resolve().parents[2]
FILES = (
    ".clang-format", ".clang-tidy", ".gitattributes", ".gitignore",
    ".pre-commit-config.yaml", "CMakeLists.txt", "CMakePresets.json",
    "README.md", "clice.toml", "pixi.toml", "pixi.lock", "vcpkg.json",
)
DIRECTORIES = ("src", "include", "tests", "cmake", ".cppkits", ".github/workflows")


def main():
    name = tomllib.loads((ROOT / "pixi.toml").read_text(encoding="utf-8"))["workspace"]["name"]
    output = ROOT / "dist" / f"{name}-template.zip"
    output.parent.mkdir(exist_ok=True)
    files = [ROOT / name for name in FILES]
    for directory in DIRECTORIES:
        files.extend(path for path in (ROOT / directory).rglob("*")
                     if path.is_file() and "__pycache__" not in path.parts
                     and path.suffix not in (".pyc", ".pyo"))
    with zipfile.ZipFile(output, "w", compression=zipfile.ZIP_DEFLATED) as archive:
        for path in sorted(files):
            archive.write(path, path.relative_to(ROOT).as_posix())
    print(f"Created {output} ({len(files)} files, {output.stat().st_size:,} bytes)")


if __name__ == "__main__":
    main()
