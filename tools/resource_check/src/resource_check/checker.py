import argparse
from pathlib import Path

from tree_sitter import Parser

from .annotations import (
    Annotations,
    iter_annotation_files,
    load_annotations,
    scan_tree,
)
from .ast_nodes import line
from .cfg import build_cfg
from .findings import Finding
from .parser import (
    iter_function_definitions,
    iter_unparsed_code,
    make_parser,
    parse_file,
)
from .rules import build_rule_kinds
from .scopes import analysing

BUNDLED_ANNOTATIONS = Path(__file__).resolve().parent / "bundled"


def check_file(path: Path, annotations: Annotations, parser: Parser) -> list[Finding]:
    tree = parse_file(path, parser)
    scan = scan_tree(tree, str(path))
    visible = annotations.copy()
    findings = list(scan.findings)
    findings.extend(visible.add_scan(scan))

    rule_kinds = build_rule_kinds(visible)
    for node in iter_unparsed_code(tree.root_node):
        findings.append(
            Finding(
                file=str(path),
                line=line(node),
                text=(
                    f"[{path}:{line(node)}] PARSE ERROR: The parser could not read this code, so the functions "
                    f"in it are not analysed. A preprocessor conditional that splits a block is the usual cause."
                ),
            )
        )
    for function_node in iter_function_definitions(tree.root_node):
        with analysing(function_node):
            cfg = build_cfg(function_node)
            for kind in rule_kinds:
                findings.extend(kind.check(cfg, str(path)))
    return findings


def iter_c_files(target: Path):
    if target.is_file():
        yield target
        return
    yield from sorted(target.rglob("*.c"))


def main(argv=None) -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument(
        "paths",
        nargs="+",
        type=Path,
        help="C file to check, or directory to search for .c and .h files",
    )
    parser.add_argument(
        "--annotations",
        action="append",
        default=[],
        type=Path,
        metavar="FILE_OR_DIR",
        help="header file or directory outside the checked paths to read annotations from (repeatable)",
    )
    args = parser.parse_args(argv)

    for path in args.paths:
        if not path.exists():
            parser.error(f"path not found: {path}")
    for path in args.annotations:
        if not path.exists():
            parser.error(f"annotation path not found: {path}")

    tree_sitter_parser = make_parser()
    checked_dirs = [path for path in args.paths if path.is_dir()]
    annotation_sources = [BUNDLED_ANNOTATIONS, *args.annotations, *checked_dirs]
    annotations, findings = load_annotations(annotation_sources, tree_sitter_parser)

    # A header reached through more than one annotation path is checked once, under its first spelling.
    headers: dict[Path, Path] = {}
    for source in [*args.annotations, *checked_dirs]:
        for header in iter_annotation_files(source):
            headers.setdefault(header.resolve(), header)
    c_files = [c_file for target in args.paths for c_file in iter_c_files(target)]
    checked_files = [*headers.values(), *c_files]
    if not checked_files:
        parser.error("no C files or headers to check")
    for path in checked_files:
        findings.extend(check_file(path, annotations, tree_sitter_parser))

    unique = {(f.file, f.line, f.text): f for f in findings}
    for finding in sorted(unique.values(), key=lambda f: (f.file, f.line)):
        print(finding)

    if unique:
        return 1
    print("SUCCESS: No resource leaks detected.")
    return 0
