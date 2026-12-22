"""Prepare the embedded copy of the two bundled AA references for D3DCompile."""
from pathlib import Path
import re
import sys


# Match quoted tokens before treating slash pairs as comments. Keep a separator
# between neighboring tokens, plus the original line count for compiler messages.
TOKEN = re.compile(rb'''"(?:\\.|[^"\\])*"|'(?:\\.|[^'\\])*'|//[^\n]*|/\*.*?\*/''', re.S)


def compact(source, name):
    # The SMAA license is the first block. FXAA's attribution, bindings and
    # complete redistribution terms precede the first block (the integration guide).
    if name == "SMAA.hlsl":
        boundary = source.index(b"*/") + 2
    elif name == "FXAA.hlsl":
        boundary = source.index(b"/*")
    else:
        raise ValueError("unknown AA reference")
    header = source[:boundary]
    body = source[boundary:]
    if b"copyright" not in header.lower() or re.search(rb"copyright|license|SPDX-", body, re.I):
        return source

    def replace(match):
        text = match[0]
        if not text.startswith(b"/"):
            return text
        return b" " + b"\n" * text.count(b"\n")

    # Only the SMAA block-comment illustration contains backslash-newline
    # pairs today. Leave future multi-line directives or continued line
    # comments untouched rather than risk joining two preprocessor tokens.
    if any(m[0].startswith(b"//") and m[0].rstrip().endswith(b"\\") for m in TOKEN.finditer(body)):
        return source
    clean = TOKEN.sub(replace, body)
    if re.search(rb"\\[ \t]*\n", clean):
        return source
    return header + b"\n".join(line.lstrip(b" \t") for line in clean.split(b"\n"))


if __name__ == "__main__":
    path = Path(sys.argv[1])
    data = path.read_bytes().replace(b"\r\n", b"\n")
    sys.stdout.buffer.write(compact(data, path.name))
