"""Keep the quick starts in both READMEs in sync with the tested examples."""

from pathlib import Path

errors = []
for readme in (Path("README.md"), Path("README.zh-CN.md")):
    text = readme.read_text(encoding="utf-8")
    for language, extension in (("cpp", "cpp"), ("python", "py")):
        source = Path(f"examples/quickstart.{extension}")
        if not source.is_file():
            continue
        code = source.read_text(encoding="utf-8")
        if f"```{language}\n{code}```" not in text:
            errors.append(f"Update the {language} block in {readme} to match {source}")

if errors:
    raise SystemExit("\n".join(errors))
