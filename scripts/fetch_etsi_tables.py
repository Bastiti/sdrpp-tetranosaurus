#!/usr/bin/env python3
# Regenerate core/acelp_tables.h from the official ETSI EN 300 395-2 reference codec.
#
# The TETRA ACELP speech-codec tables (LSP codebooks, gain quantiser, log/pow and the
# fractional-pitch interpolation filter) are ETSI copyright and are NOT redistributed in
# this repository. This script downloads the reference package from the ETSI deliver
# portal (or reads a local --zip given offline), parses the exact integer values out of
# the reference C sources, and writes a header that is byte-for-byte identical to the
# acelp_tables.h this project used to ship. The decoder that consumes the tables
# (core/acelp.cpp) is an independent clean-room implementation and stays in the tree.
#
# Standard library only (urllib, zipfile, re, hashlib, ...). No third-party deps.
import argparse
import ast
import hashlib
import io
import os
import re
import sys
import urllib.request
import zipfile

# Official ETSI deliverable (EN 300 395-2, the TETRA speech codec, with its C reference code).
DEFAULT_URL = ("https://www.etsi.org/deliver/etsi_en/300300_300399/30039502/"
               "01.03.03_60/en_30039502v010303p0.zip")

# SHA-256 of the fully generated header for the tables this project was built against.
# A mismatch is not fatal (a future ETSI revision could reformat or extend the sources),
# but it flags that the regenerated values differ from the ones the tests expect.
# Verified identical from ETSI EN 300 395-2 editions 01.03.01 and 01.03.03.
EXPECTED_SHA256 = "924435759b1a27ae222ed9da11dcf9aadde2e7f874b04e0d075a350695288ce5"

# Each entry: output array name, expected length, the ETSI identifier that declares it, and
# (optionally) the ETSI function the array is a local of. The reference package also carries
# an unrelated AMR codec whose sources we ignore by restricting the search to its "c-code"
# directory.
TABLES = [
    ("LSP_DICO1", 768,  "dico1_clsp", None),
    ("LSP_DICO2", 1536, "dico2_clsp", None),
    ("LSP_DICO3", 2048, "dico3_clsp", None),
    ("QUA_ENER",  128,  "t_qua_ener", None),
    ("TAB_LOG2",  33,   "tab_log2",   None),
    ("TAB_POW2",  33,   "tab_pow2",   None),
    # The +1/3-sample interpolation filter is a local `coef[32]` of Inter32_1_3(); the -1/3
    # filter is the same taps reversed, so the decoder only needs this one.
    ("INTER32",   32,   "coef",       "Inter32_1_3"),
]

INT16_MIN, INT16_MAX = -32768, 32767
VALUES_PER_LINE = 12


def log(msg):
    print(f"fetch_etsi_tables: {msg}", file=sys.stderr)


def die(msg):
    log("ERROR: " + msg)
    sys.exit(1)


def load_zip_bytes(args):
    if args.zip:
        log(f"reading local archive {args.zip}")
        try:
            with open(args.zip, "rb") as f:
                return f.read()
        except OSError as e:
            die(f"cannot read --zip {args.zip}: {e}")
    log(f"downloading {args.url}")
    req = urllib.request.Request(args.url, headers={"User-Agent": "Mozilla/5.0"})
    try:
        with urllib.request.urlopen(req, timeout=args.timeout) as resp:
            return resp.read()
    except Exception as e:  # noqa: BLE001 - urllib raises a grab-bag of errors
        die(f"download failed: {e}\n"
            f"       Pass a local copy with --zip <path>, or build with "
            f"-DENABLE_ETSI_ACELP=OFF for an audio-free build.")


def read_c_sources(zip_bytes):
    """Return the concatenated, comment-stripped C/H/TAB text of the reference codec."""
    try:
        zf = zipfile.ZipFile(io.BytesIO(zip_bytes))
    except zipfile.BadZipFile as e:
        die(f"not a valid zip archive: {e}")
    chunks = []
    for name in zf.namelist():
        low = name.lower()
        if "c-code/" not in low:
            continue
        if not low.endswith((".c", ".h", ".tab")):
            continue
        text = zf.read(name).decode("latin-1")
        chunks.append(strip_comments(text))
    if not chunks:
        die("no c-code/*.{c,h,tab} sources found in the archive (unexpected layout)")
    return "\n".join(chunks)


def strip_comments(text):
    text = re.sub(r"/\*.*?\*/", " ", text, flags=re.S)
    text = re.sub(r"//[^\n]*", " ", text)
    return text


def eval_int_expr(expr, var):
    """Safely evaluate a C integer constant expression (ints, + - * / % and parentheses)."""
    try:
        node = ast.parse(expr, mode="eval").body
        return _eval_node(node)
    except (SyntaxError, ValueError) as e:
        die(f"{var}: cannot evaluate table element {expr!r}: {e}")


def _eval_node(n):
    if isinstance(n, ast.Constant) and isinstance(n.value, int):
        return n.value
    if isinstance(n, ast.UnaryOp) and isinstance(n.op, (ast.UAdd, ast.USub)):
        v = _eval_node(n.operand)
        return v if isinstance(n.op, ast.UAdd) else -v
    if isinstance(n, ast.BinOp):
        a, b = _eval_node(n.left), _eval_node(n.right)
        op = n.op
        if isinstance(op, ast.Add):
            return a + b
        if isinstance(op, ast.Sub):
            return a - b
        if isinstance(op, ast.Mult):
            return a * b
        if isinstance(op, (ast.Div, ast.FloorDiv)):
            return int(a / b)  # C integer division truncates toward zero
        if isinstance(op, ast.Mod):
            return a - b * int(a / b)
    raise ValueError("unsupported expression")


def match_brace(text, open_idx):
    """Given the index of a '{', return the index of its matching '}'."""
    depth = 0
    for i in range(open_idx, len(text)):
        c = text[i]
        if c == "{":
            depth += 1
        elif c == "}":
            depth -= 1
            if depth == 0:
                return i
    raise ValueError("unbalanced braces")


def extract_values(text, var, enclosing, expected_len):
    search = text
    if enclosing:
        fm = re.search(r"\b" + re.escape(enclosing) + r"\s*\([^)]*\)\s*\{", text)
        if not fm:
            die(f"function {enclosing}() not found (needed for {var})")
        body_end = match_brace(text, fm.end() - 1)
        search = text[fm.end() - 1:body_end]
    dm = re.search(r"\b" + re.escape(var) + r"\s*\[[^\]]*\]\s*=\s*\{", search)
    if not dm:
        die(f"array {var}[] definition not found in the reference sources")
    inner_start = search.index("{", dm.end() - 1)
    inner_end = match_brace(search, inner_start)
    inner = search[inner_start + 1:inner_end]
    # The reference stores several tables as constant expressions (e.g. "16231 * 2"), so each
    # comma-separated element is evaluated as a C integer constant expression, not grabbed raw.
    values = []
    for elem in inner.split(","):
        elem = re.sub(r"\s+", " ", elem).strip()
        if elem:
            values.append(eval_int_expr(elem, var))
    if len(values) != expected_len:
        die(f"{var}: parsed {len(values)} values, expected {expected_len}")
    for v in values:
        if not (INT16_MIN <= v <= INT16_MAX):
            die(f"{var}: value {v} out of int16 range")
    return values


def format_array(name, length, values):
    out = [f"    static const int16_t {name}[{length}] = {{"]
    for i in range(0, length, VALUES_PER_LINE):
        row = values[i:i + VALUES_PER_LINE]
        out.append("        " + "".join(f"{v}, " for v in row).rstrip() )
    out.append("    };")
    return out


def build_header(tables):
    lines = [
        "// Tables of the TETRA ACELP speech codec (ETSI EN 300 395-2), extracted from the standard's reference data.",
        "// Data only; the decoder that uses them is core/acelp.cpp.",
        "#pragma once",
        "#include <cstdint>",
        "",
        "namespace tetra {",
        "namespace acelp {",
        "",
    ]
    for name, length, values in tables:
        if name == "INTER32":
            lines.append("    // Fractional pitch interpolation filter for +1/3 sample; "
                         "the -1/3 filter is the same taps reversed")
        lines.extend(format_array(name, length, values))
        lines.append("")
    lines.append("}")
    lines.append("}")
    return "\n".join(lines) + "\n"


def main():
    ap = argparse.ArgumentParser(description="Generate acelp_tables.h from the ETSI EN 300 395-2 reference codec.")
    ap.add_argument("output", help="path of the header to write (e.g. build/generated/acelp_tables.h)")
    ap.add_argument("--zip", help="use a local ETSI .zip instead of downloading")
    ap.add_argument("--url", default=DEFAULT_URL, help="override the ETSI download URL")
    ap.add_argument("--timeout", type=int, default=60, help="download timeout in seconds")
    ap.add_argument("--print-sha", action="store_true",
                    help="print the SHA-256 of the generated header and exit without writing")
    args = ap.parse_args()

    sources = read_c_sources(load_zip_bytes(args))
    tables = []
    for name, length, var, enclosing in TABLES:
        values = extract_values(sources, var, enclosing, length)
        log(f"{name}: {len(values)} values OK")
        tables.append((name, length, values))

    header = build_header(tables)
    digest = hashlib.sha256(header.encode("utf-8")).hexdigest()

    if args.print_sha:
        print(digest)
        return
    if EXPECTED_SHA256 and digest != EXPECTED_SHA256:
        log(f"WARNING: generated header sha256 {digest}")
        log(f"         differs from the expected {EXPECTED_SHA256};")
        log("         the ETSI source may be a different revision than this project was verified against.")

    os.makedirs(os.path.dirname(os.path.abspath(args.output)), exist_ok=True)
    tmp = args.output + ".tmp"
    with open(tmp, "w", newline="\n") as f:
        f.write(header)
    os.replace(tmp, args.output)
    log(f"wrote {args.output} ({len(header)} bytes, sha256 {digest[:16]}...)")


if __name__ == "__main__":
    main()
