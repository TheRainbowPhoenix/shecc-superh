#!/usr/bin/env python3
"""Build SH4CC black-box test programs from unmodified Toybox C modules.

The upstream .c source is inserted byte-for-byte between:
  (1) a minimal prelude defining constants/types normally supplied by headers,
  (2) an independent 'observed[16]' and main() correctness harness.
No upstream function body or line is rewritten. A separately compiled host-GCC
fixture uses the exact upstream headers, so both paths check the same behavior.

RuK execution itself is done by tests/sh4cc_advanced_ruk_test.py.
"""
import argparse
import hashlib
import json
from pathlib import Path
import subprocess

PARSER_TEST = r'''
unsigned int observed[16];
char text0[] = "echo 'hello world' again";
char text1[] = "a b c";
char text2[] = "'broken";
char text3[] = "";
const char *argv[16];
int main(void)
{
    observed[0] = shell_parse(text0, argv);
    observed[1] = shell_parse(text1, argv);
    observed[2] = shell_parse(text2, argv);
    observed[3] = shell_parse(text3, argv);
    return observed[0] != 3 || observed[1] != 3 ||
           observed[2] != 0xffffffffu || observed[3] != 0;
}
'''
PARSER_OBSERVED = [3, 3, 0xffffffff] + [0] * 13

NAMES_TEST = r'''
unsigned int observed[16];
int main(void)
{
    observed[0] = shell_name_valid("readme.txt", 0);
    observed[1] = shell_name_valid("A_B-01.C", 0);
    observed[2] = shell_name_valid("123456789012", 1);
    observed[3] = shell_name_valid("123456789", 0);
    observed[4] = shell_name_valid("1234567890123", 1);
    observed[5] = shell_name_valid("a.toolong", 0);
    observed[6] = shell_name_valid("a.b.c", 0);
    observed[7] = shell_name_valid("../file", 0);
    observed[8] = shell_name_valid("", 0);
    observed[9] = shell_name_valid("bad name", 1);
    observed[10] = shell_path_valid("\\\\drv0\\CASIO\\TOYBX\\_CONTENT\\notes.txt", 0);
    observed[11] = shell_path_valid("\\\\crd0\\SHORT\\123456789012", 1);
    observed[12] = shell_path_valid("\\\\drv0\\LONGDIRECTORY\\ok.txt", 0);
    observed[13] = shell_path_valid("\\\\drv0\\foo\\longfilename.txt", 0);
    observed[14] = shell_path_valid("\\\\drv0\\folder\\", 1);
    observed[15] = shell_path_valid("\\\\drv0", 1);
    return observed[0] != 1 || observed[1] != 1 || observed[2] != 1 ||
           observed[3] != 0 || observed[4] != 0 || observed[5] != 0 ||
           observed[6] != 0 || observed[7] != 0 || observed[8] != 0 ||
           observed[9] != 0 || observed[10] != 1 || observed[11] != 1 ||
           observed[12] != 0 || observed[13] != 0 || observed[14] != 0 ||
           observed[15] != 0;
}
'''
NAMES_OBSERVED = [1, 1, 1] + [0] * 7 + [1, 1] + [0] * 4

def macros(header, names):
    found = []
    for name in names:
        lines = [line for line in header.splitlines()
                 if line.startswith("#define " + name + " ")]
        if len(lines) != 1:
            raise ValueError(f"Cannot extract unique Toybox header definition: {name}")
        found.append(lines[0])
    return "\n".join(found) + "\n"

def make_case(toybox, output, name, source_name, prelude, harness, values):
    original = (toybox / "src" / source_name).read_bytes()
    if not original or b"\x00" in original:
        raise ValueError("Invalid upstream Toybox C source")
    source = original.decode("utf-8")
    # Do not modify, reformat, preprocess, or substitute content in source.
    (output / (name + ".c")).write_text(prelude + source + "\n" + harness)
    host = output / (name + "-host.c")
    host.write_text(source + "\n" + harness)
    exe = output / (name + "-gcc")
    subprocess.run(
        ["cc", "-std=c99", "-O2", "-Wall", "-Wextra",
         "-I" + str(toybox / "include"), str(host), "-o", str(exe)],
        check=True)
    subprocess.run([str(exe)], check=True)
    return {
        "name": name, "expected": {"return": 0, "observed": values},
        "upstream_source": "src/" + source_name,
        "sha256": hashlib.sha256(original).hexdigest(),
        "source_bytes": len(original)
    }

def main():
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("--toybox", type=Path, required=True)
    cli.add_argument("--out", type=Path, required=True)
    args = cli.parse_args()
    toybox = args.toybox.resolve(strict=True)
    out = args.out.resolve()
    out.mkdir(parents=True, exist_ok=True)

    parser_prefix = macros(
        (toybox / "include/shell_format.h").read_text(),
        ["SHELL_MAX_ARGS"])
    names_prefix = (
        "typedef unsigned int size_t;\n"
        + macros((toybox / "include/shell_names.h").read_text(),
                 ["SHELL_DIR_NAME_MAX", "SHELL_FILE_STEM_MAX",
                  "SHELL_FILE_EXT_MAX"]))
    cases = [
        make_case(toybox, out, "toybox_parser", "parser.c", parser_prefix,
                  PARSER_TEST, PARSER_OBSERVED),
        make_case(toybox, out, "toybox_names", "names.c", names_prefix,
                  NAMES_TEST, NAMES_OBSERVED),
    ]
    (out / "golden.json").write_text(
        json.dumps({"cases": [{"name": c["name"],
                               "expected": c["expected"]} for c in cases]},
                   indent=2) + "\n")
    (out / "origin.json").write_text(json.dumps(cases, indent=2) + "\n")
    for case in cases:
        print(f"PASS host GCC on exact upstream {case['upstream_source']} "
              f"sha256={case['sha256']}", flush=True)

if __name__ == "__main__":
    main()
