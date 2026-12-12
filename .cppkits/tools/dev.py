"""Prepare the development environment and remember the user's CMake preset."""
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
from tempfile import NamedTemporaryFile

ROOT = Path(os.environ.get("PIXI_PROJECT_ROOT", ".")).resolve()
TOOLS = ROOT / ".tools"
WINDOWS = sys.platform == "win32"
SELECTION = TOOLS / "environments" / os.environ.get("PIXI_ENVIRONMENT_NAME", "default") / "preset"


def selected_preset() -> str:
    if SELECTION.is_file():
        return SELECTION.read_text(encoding="utf-8")
    return os.environ.get("CPPKITS_PROFILE", "dev")


def run(*args: str | Path) -> None:
    print("+", " ".join(map(str, args)), flush=True)
    subprocess.run(list(map(str, args)), cwd=ROOT, check=True)


def prepare_vcpkg() -> Path:
    executable = "vcpkg.exe" if WINDOWS else "vcpkg"
    managed = TOOLS / "vcpkg"
    repo = (ROOT / Path(os.environ.get("VCPKG_ROOT") or managed).expanduser()).resolve()
    if repo != managed.resolve():
        for path in (repo / executable, repo / "scripts/buildsystems/vcpkg.cmake"):
            if not path.is_file():
                raise RuntimeError(f"Invalid VCPKG_ROOT: missing {path}")
        if not os.access(repo / executable, os.X_OK):
            raise RuntimeError(f"Invalid VCPKG_ROOT: cannot execute {repo / executable}")
        return repo

    baseline = json.loads((ROOT / "vcpkg.json").read_text(encoding="utf-8")).get("builtin-baseline")
    if not baseline:
        raise RuntimeError("Set builtin-baseline in vcpkg.json or point VCPKG_ROOT to a bootstrapped vcpkg checkout.")
    if not (repo / ".git").exists():
        run("git", "init", repo)
        run("git", "-C", repo, "remote", "add", "origin",
            "https://github.com/microsoft/vcpkg.git")
    head = subprocess.run(["git", "-C", str(repo), "rev-parse", "HEAD"],
                          capture_output=True, text=True).stdout.strip()
    if head != baseline:
        run("git", "-C", repo, "fetch", "--depth=1", "origin", baseline)
        run("git", "-C", repo, "checkout", "--detach", baseline)
    tool_stamp = TOOLS / "vcpkg-version.txt"
    if (not (repo / executable).exists() or not tool_stamp.exists()
            or tool_stamp.read_text() != baseline):
        if WINDOWS:
            run("cmd.exe", "/d", "/c", str(repo / "bootstrap-vcpkg.bat"), "-disableMetrics")
        else:
            run("sh", repo / "bootstrap-vcpkg.sh", "-disableMetrics")
        tool_stamp.write_text(baseline)
    return repo


def prepare_environment() -> None:
    override = os.environ.get("CPPKITS_XCLANG_TOOLCHAIN")
    prefix = Path(os.environ.get("CONDA_PREFIX", sys.prefix))
    toolchain = Path(override or prefix / "opt/xclang/lib/cmake/xclang/toolchain.cmake")
    if not toolchain.is_file():
        if override:
            raise RuntimeError(f"Missing xclang toolchain: {toolchain}")
        if WINDOWS and not shutil.which("cl"):
            raise RuntimeError("Install Visual Studio Build Tools with Desktop development with C++ and the Windows SDK")
        if not WINDOWS and not shutil.which(os.environ.get("CXX", "c++")):
            raise RuntimeError("Install a C++ compiler (GCC/Clang on Linux, Xcode Command Line Tools on macOS)")
    if (ROOT / "vcpkg.json").is_file():
        print(f"Using vcpkg at {prepare_vcpkg()}", flush=True)


def configure(*cmake_args: str) -> None:
    # The optional first argument selects a preset; forward flags such as --fresh.
    explicit = cmake_args and not cmake_args[0].startswith("-")
    if explicit:
        preset, cmake_args = cmake_args[0], cmake_args[1:]
    else:
        preset = selected_preset()
    if any(arg == "--preset" or arg.startswith("--preset=") for arg in cmake_args):
        raise RuntimeError("Pass the preset as the first argument: pixi run config <preset>")
    run("cmake", "--preset", preset, *cmake_args)
    if explicit:
        SELECTION.parent.mkdir(parents=True, exist_ok=True)
        with NamedTemporaryFile(mode="w", encoding="utf-8", dir=SELECTION.parent, delete=False) as tmp:
            tmp.write(preset)
        os.replace(tmp.name, SELECTION)


def main() -> None:
    if len(sys.argv) < 2:
        sys.exit("Usage: dev.py {prepare|configure|preset} [args...]")
    action, *args = sys.argv[1:]
    if action == "prepare":
        if args:
            sys.exit("Usage: dev.py prepare")
        prepare_environment()
    elif action == "configure":
        configure(*args)
    elif action == "preset":
        print(selected_preset())
    else:
        raise RuntimeError(f"Unknown action: {action}")


if __name__ == "__main__":
    try:
        main()
    except (RuntimeError, subprocess.CalledProcessError) as error:
        print(f"ERROR: {error}", file=sys.stderr)
        sys.exit(1)
