#!/usr/bin/env python3
"""Build the local source reference with Doxygen; no cross compiler is needed.

Run through `make source-doc`; output is docs/source-doc/index.html. C/header
and Python inputs go to Doxygen unchanged. Assembly contracts become .dox pages
linked to escaped, line-numbered listings of the original files. Tests, build
trees and DonkeyKong are excluded. This is extraction, not documentation review.
"""

from __future__ import annotations

import argparse
import hashlib
import html
import json
from pathlib import Path
import re
import shutil
import subprocess
import tempfile


ROOT = Path(__file__).resolve().parents[1]
OUTPUT = ROOT / "docs/source-doc"
SOURCE_ROOTS = ("abi", "boot", "drivers", "formats", "kernel", "platform", "recovery",
                "user", "UserSoftware", "tools")
EXTENSIONS = {".c", ".h", ".py", ".asm", ".inc"}
ROUTINE = re.compile(r"^\s*;\s*Routine:\s*(.+?)\s*$")
COMMENT = re.compile(r"^\s*;(.*)$")


def source_paths() -> list[Path]:
    """Return sorted production inputs; omit tests, build trees and DonkeyKong.

    Paths are repository-relative. Symlinks are omitted so documentation cannot
    follow source aliases outside the checkout. No input is modified.
    """
    paths = []
    for name in SOURCE_ROOTS:
        for path in (ROOT / name).rglob("*"):
            rel = path.relative_to(ROOT)
            parts = [part.lower() for part in rel.parts]
            if any(part in {"tests", "test", "donkeykong", "__pycache__"}
                   or part.startswith("build") for part in parts):
                continue
            if (path.suffix in EXTENSIONS and path.is_file()
                    and not any(parent.is_symlink() for parent in (path, *path.parents))
                    and not path.name.startswith("test_")):
                paths.append(rel)
    return sorted(paths)


def page_id(path: Path) -> str:
    """Return a stable Doxygen-safe identifier unique to this relative path."""
    return "asm_" + hashlib.sha256(path.as_posix().encode()).hexdigest()[:20]


def doxygen_literal(text: str) -> str:
    """Escape literal text for HTML embedded inside a Doxygen comment.

    HTML escaping alone leaves Doxygen commands and the comment terminator
    active. Encode those too, preserving their displayed spelling.
    """
    return (html.escape(text).replace("@", "&#64;").replace("\\", "&#92;")
            .replace("*/", "*&#47;"))


def assembly_page(path: Path, generated: Path, site: Path) -> int:
    """Write one assembly reference and exact escaped source listing; return count.

    Consecutive semicolon lines beginning with Routine: form a contract. Blank
    physical lines end it; labels and instructions are never interpreted as C.
    Each occurrence has a separate section, even when symbols repeat. Unmarked
    routines remain visible in the full listing, without invented ABI contracts.
    Writes only under generated/site; decoding and filesystem errors propagate.
    """
    # Phase 1: Preserve every source line in a directly addressable HTML listing.
    lines = (ROOT / path).read_text(encoding="utf-8").splitlines()
    identity = page_id(path)
    listing = site / "asm" / f"{identity}.html"
    listing.parent.mkdir(parents=True, exist_ok=True)
    title = html.escape(path.as_posix())
    listing.write_text(
        '<!doctype html><html lang="en"><meta charset="utf-8">'
        f'<title>{title}</title><style>body{{font-family:monospace}}'
        '.line{display:block;white-space:pre}.line:target{background:#fff3ac}'
        '.number{color:#777;text-decoration:none;margin-right:1.5em}</style>'
        f'<a href="../{identity}.html">Back to contracts</a><h1>{title}</h1><pre>'
        + "".join(f'<span class="line" id="L{i}"><a class="number" href="#L{i}">'
                  f'{i:5}</a>{html.escape(line)}</span>'
                  for i, line in enumerate(lines, 1)) + '</pre></html>\n',
        encoding="utf-8")
    # Phase 2: Extract explicit contracts only, preserving their literal text.
    sections = []
    for index, line in enumerate(lines):
        match = ROUTINE.match(line)
        if not match:
            continue
        contract = []
        for following in lines[index:]:
            comment = COMMENT.match(following)
            if comment is None or (contract and ROUTINE.match(following)):
                break
            contract.append(comment.group(1).removeprefix(" "))
        sections.append(
            f"@section {identity}_{index} {doxygen_literal(match.group(1))}\n"
            "@htmlonly\n"
            f'<p><a href="asm/{identity}.html#L{index + 1}">Source line {index + 1}'
            ' and implementation walkthrough</a></p>\n<pre>'
            + doxygen_literal("\n".join(contract))
            + "</pre>\n@endhtmlonly\n")
    # Phase 3: Emit a standalone page; source links remain valid after publication.
    (generated / f"{identity}.dox").write_text(
        f"/** @page {identity} {path.as_posix()}\n"
        "@htmlonly\n"
        f'<p><a href="asm/{identity}.html">Complete assembly source</a></p>\n'
        "@endhtmlonly\n"
        + ("\n".join(sections) if sections else
           "No Routine: contracts in this file; consult the complete source listing.\n")
        + "*/\n", encoding="utf-8")
    return len(sections)


def quote(value: Path | str) -> str:
    """Quote a Doxygen configuration value, escaping backslashes and quotes."""
    return '"' + str(value).replace('\\', '\\\\').replace('"', '\\"') + '"'


def build(doxygen: str) -> None:
    """Generate and validate a staged site, then replace docs/source-doc.

    doxygen names one executable, not a shell command. Generator failure keeps
    the previous site. Successful publication replaces generated output only;
    removal/move errors can leave no published site. No product build is invoked.
    """
    # Phase 1: Resolve prerequisites and stage inputs outside the published site.
    executable = shutil.which(doxygen)
    if executable is None:
        raise RuntimeError(f"Doxygen executable not found: {doxygen}")
    if OUTPUT.is_symlink():
        raise RuntimeError(f"Refusing symlink output: {OUTPUT}")
    paths = source_paths()
    with tempfile.TemporaryDirectory(prefix=".source-doc-", dir=ROOT / "docs") as tmp:
        stage = Path(tmp)
        generated = stage / "inputs"
        site = stage / "site"
        generated.mkdir()
        site.mkdir()
        inputs = []
        contracts = 0
        assembly = []
        for path in paths:
            if path.suffix in {".asm", ".inc"}:
                contracts += assembly_page(path, generated, site)
                assembly.append(path)
            else:
                inputs.append(ROOT / path)
        (generated / "index.dox").write_text(
            '/** @mainpage KonaOS Mk2 source reference\n'
            'Generated from the current checkout with `make source-doc`.\n\n'
            'Browse **Files** for C/header definitions and **Classes/Namespaces** '
            'for Python tools. Assembly contracts and full source listings are below.\n\n'
            'Source listings retain inline algorithm phases. These pages describe '
            'the source; generation does not certify completeness or runtime behavior. '
            'Architecture and developer guides remain in the repository docs directory.\n\n'
            '@section assembly Assembly files\n'
            + ''.join(f'- @ref {page_id(p)} "{p.as_posix()}"\n' for p in assembly)
            + '*/\n', encoding="utf-8")
        inputs += sorted(generated.glob("*.dox"))
        config = (ROOT / "tools/source-doc.doxyfile").read_text()
        config += '\nINPUT = ' + ' \\\n    '.join(quote(p) for p in inputs)
        config += f'\nOUTPUT_DIRECTORY = {quote(site)}\n'
        config += f'STRIP_FROM_PATH = {quote(ROOT)} {quote(generated)}\n'
        config += f'WARN_LOGFILE = {quote(site / "warnings.log")}\n'
        doxyfile = stage / "Doxyfile"
        doxyfile.write_text(config, encoding="utf-8")
        # Phase 2: Run Doxygen without a shell; retain diagnostics with the site.
        result = subprocess.run([executable, str(doxyfile)], cwd=ROOT,
                                text=True, capture_output=True)
        (site / "generation.log").write_text(result.stdout + result.stderr)
        if result.returncode or not (site / "index.html").is_file():
            raise RuntimeError(f"Doxygen failed ({result.returncode}):\n"
                               + result.stdout + result.stderr
                               + ((site / "warnings.log").read_text()
                                  if (site / "warnings.log").exists() else ""))
        for path in assembly:
            if not (site / f"{page_id(path)}.html").is_file():
                raise RuntimeError(f"Doxygen did not generate the assembly page for {path}")
        manifest = {"inputs": [p.as_posix() for p in paths],
                    "assembly_files": len(assembly), "assembly_contracts": contracts,
                    "sha256": {p.as_posix(): hashlib.sha256((ROOT / p).read_bytes()).hexdigest()
                               for p in paths}}
        (site / "inputs.json").write_text(json.dumps(manifest, indent=2) + "\n")
        # Phase 3: Publish only after the generator produced its entry page.
        if OUTPUT.exists():
            shutil.rmtree(OUTPUT)
        shutil.move(str(site), OUTPUT)
    print(f"Source documentation: {OUTPUT / 'index.html'}")
    print(f"{len(paths)} input files; {len(assembly)} assembly files; {contracts} assembly contracts")
    print(f"Doxygen diagnostics: {OUTPUT / 'warnings.log'}")


def main() -> int:
    """Parse CLI options; build or clean generated output, returning 0 or 1.

    Argparse reports syntax errors with status 2. Expected I/O and generator
    failures print a diagnostic; clean refuses a symlink just as build does.
    """
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--doxygen", default="doxygen", help="Doxygen executable path/name")
    parser.add_argument("--clean", action="store_true", help="remove docs/source-doc only")
    args = parser.parse_args()
    try:
        if args.clean:
            if OUTPUT.is_symlink():
                raise RuntimeError(f"Refusing symlink output: {OUTPUT}")
            if OUTPUT.exists():
                shutil.rmtree(OUTPUT)
        else:
            build(args.doxygen)
    except (OSError, RuntimeError) as exc:
        parser.exit(1, f"source-doc: {exc}\n")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
