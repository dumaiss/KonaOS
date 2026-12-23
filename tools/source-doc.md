# Source reference generation

Run `make source-doc` from the repository root, then open
`docs/source-doc/index.html`. Python 3.10 or newer and Doxygen are required;
`make source-doc DOXYGEN=/path/to/doxygen` selects another installation.
No cross compiler, Graphviz or LaTeX is needed.

The target regenerates the HTML site, including search, C/header and Python
references, and source-browser pages. Structured assembly `; Routine:` blocks
become per-file pages with routine sections. Every assembly/include file also
gets a complete line-numbered listing, retaining its inline algorithm phases.
Assembly symbols are documentation sections, not fabricated C prototypes or
inferred call graphs. Unmarked labels remain available in the source listing.

`tools/source_doc.py` selects production inputs in the ABI, boot, drivers,
formats, kernel, platform, recovery, user, UserSoftware and tools trees.
It excludes test directories, `test_` files, build trees, symlinks and DonkeyKong.
`docs/source-doc/inputs.json` records every selected input and its SHA256.
The tool does not import or execute those inputs.

`tools/source-doc.doxyfile` controls Doxygen presentation and SDCC macro handling.
Python docstrings are rendered as literal text. The adapter preserves assembly
contract text and escapes Doxygen/HTML metacharacters. Doxygen diagnostics are
retained in `docs/source-doc/warnings.log` and `generation.log`; existing comment
or parser warnings do not establish incomplete generation or certify coverage.
Review the diagnostics when changing comments. Generated references supplement
the architecture and developer guides; they do not replace their explanations.

Generation runs in a temporary directory and leaves the previous site intact
if Doxygen fails. A successful run replaces the generated directory; do not put
handwritten files there. `make source-doc-clean` removes only that directory.
Generated files are ignored by Git. Documentation-only targets skip the system
manifest include and image build graph. Ordinary and mixed build requests keep
the existing build behavior.
