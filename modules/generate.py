"""Regenerate the public module from the umbrella header with clice modularize."""

import argparse
import json
import re
import shutil
import subprocess
import tempfile
from pathlib import Path


def render(compiler, workspace):
    modules = Path(__file__).resolve().parent
    shutil.copytree(modules.parent / "include", workspace / "include")
    source = workspace / "consumer.cpp"
    source.write_text("#include <fastbdf/fastbdf.hpp>\n", encoding="utf-8")
    command = {
        "directory": str(workspace),
        "file": str(source),
        "arguments": [compiler, "-std=c++20", "-Iinclude", "-c", str(source)],
    }
    (workspace / "compile_commands.json").write_text(
        json.dumps([command]), encoding="utf-8"
    )
    subprocess.run(["clice", "index"], cwd=workspace, check=True)
    subprocess.run(
        [
            "clice",
            "modularize",
            "--partition",
            modules / "partition.json",
            "--out",
            "wrap",
            "--no-mirrors",
        ],
        cwd=workspace,
        check=True,
    )
    wrapper = (workspace / "wrap/fastbdf.cppm").read_text(encoding="utf-8")
    blocks = []
    for namespace in ("fastbdf", "fastbdf::bdf_status"):
        match = re.search(
            rf"^export namespace {namespace} \{{\n(.*?)^\}}$",
            wrapper,
            re.MULTILINE | re.DOTALL,
        )
        if not match:
            raise ValueError(f"missing clice export block for {namespace}")
        blocks.append(
            f"export namespace {namespace}\n{{\n{match[1]}}}  // namespace {namespace}\n"
        )
    return (
        "module;\n\n#include <fastbdf/fastbdf.hpp>\n\nexport module fastbdf;\n\n"
        + "\n".join(blocks)
    )


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "compiler", help="clang++ executable with a configured C++20 standard library"
    )
    parser.add_argument("--check", action="store_true")
    args = parser.parse_args()
    compiler = shutil.which(args.compiler)
    if not compiler:
        parser.error(f"compiler not found: {args.compiler}")
    with tempfile.TemporaryDirectory() as tmp:
        interface = render(str(Path(compiler).resolve()), Path(tmp))
    output = Path(__file__).with_name("fastbdf.cppm")
    if args.check:
        if interface != output.read_text(encoding="utf-8"):
            raise SystemExit(
                "fastbdf.cppm differs from the public clice exports. Run without --check to regenerate."
            )
    else:
        output.write_text(interface, encoding="utf-8", newline="\n")
