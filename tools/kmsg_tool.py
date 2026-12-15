#!/usr/bin/env python3
# [MODS] Stage B1 tool: unpack and repack Four Swords Anniversary Edition (KQ9E) KMSG files
# (all.kmsg, us.kmsg) to/from UTF-8 JSON for translation and dialogue modding.
"""Unpack and repack KQ9E KMSG message tables (all.kmsg / us.kmsg) <-> JSON."""

from __future__ import annotations

import argparse
import json
import re
import struct
import sys
from pathlib import Path

KMSG_MAGIC = b"KMSG"
LANG_SLOTS = 10
SLOT_NAMES = {
    0: "jp",
    1: "en_us",
    2: "en_eu",
    3: "de",
    4: "fr_eu",
    5: "fr_us",
    6: "es_eu",
    7: "es_us",
    8: "it",
    9: "unused9",
}
NAME_TO_SLOT = {v: k for k, v in SLOT_NAMES.items()}

# Number of u16 arguments following cmd (for commands that use fixed u16 operands).
CMD_U16_ARGS = {
    0x00: 0,  # end of message
    0x01: 0,  # newline
    0x02: 1,  # wait / pause
    0x03: 1,  # delay / speed
    0x04: 0,  # page break
    0x05: 1,
    0x06: 0,  # choice marker
    0x07: 1,  # window / speaker style
    0x08: 1,  # text color
    0x09: 1,
    0x0A: 1,
    0x0B: 1,
    0x0C: 1,
    0x0D: 3,
    0x0E: 0,  # end choice block
    0x11: 1,  # icon / glyph
    0x13: 0,  # end ruby (slot 0)
}

TAG_RE = re.compile(r"\{([a-zA-Z0-9_]+)(?::([^}]*))?\}")


def _decode_slot0_utf16(chunk: bytes) -> str:
    if len(chunk) % 2 != 0:
        raise ValueError(f"slot 0 chunk length {len(chunk)} is not even")
    out: list[str] = []
    text_units: list[int] = []
    pos = 0
    n = len(chunk)

    def flush_text() -> None:
        if text_units:
            raw = struct.pack(f"<{len(text_units)}H", *text_units)
            out.append(raw.decode("utf-16-le").replace("{", "{{").replace("}", "}}"))
            text_units.clear()

    while pos < n:
        u = struct.unpack_from("<H", chunk, pos)[0]
        if u == 0x007F:
            flush_text()
            pos += 2
            cmd = struct.unpack_from("<H", chunk, pos)[0]
            pos += 2
            if cmd == 0x0012:
                ruby_units: list[int] = []
                while pos < n:
                    ru = struct.unpack_from("<H", chunk, pos)[0]
                    pos += 2
                    if ru == 0:
                        break
                    ruby_units.append(ru)
                ruby_txt = struct.pack(f"<{len(ruby_units)}H", *ruby_units).decode("utf-16-le")
                ruby_txt = ruby_txt.replace("{", "{{").replace("}", "}}")
                out.append(f"{{ruby:{ruby_txt}}}")
            elif cmd == 0x0013:
                out.append("{/ruby}")
            elif cmd in CMD_U16_ARGS:
                argc = CMD_U16_ARGS[cmd]
                args = struct.unpack_from(f"<{argc}H", chunk, pos) if argc else ()
                pos += argc * 2
                out.append(_format_tag(cmd, args))
            else:
                raise ValueError(f"unknown KMSG slot0 command 0x{cmd:02x}")
        else:
            text_units.append(u)
            pos += 2
    flush_text()
    return "".join(out)


def _decode_utf8_slot(chunk: bytes) -> str:
    out: list[str] = []
    text_bytes = bytearray()
    pos = 0
    n = len(chunk)

    def flush_text() -> None:
        if text_bytes:
            out.append(text_bytes.decode("utf-8").replace("{", "{{").replace("}", "}}"))
            text_bytes.clear()

    while pos < n:
        if chunk[pos] == 0x7F:
            flush_text()
            # 0x7F is followed by 1 alignment 0x00 byte iff 0x7F sits at an even byte offset.
            if (pos & 1) == 0:
                if pos + 1 >= n or chunk[pos + 1] != 0:
                    raise ValueError(f"expected alignment 0x00 after 0x7F at even offset {pos}")
                pos += 2
            else:
                pos += 1
            cmd = struct.unpack_from("<H", chunk, pos)[0]
            pos += 2
            if cmd not in CMD_U16_ARGS:
                raise ValueError(f"unknown KMSG command 0x{cmd:02x}")
            argc = CMD_U16_ARGS[cmd]
            args = struct.unpack_from(f"<{argc}H", chunk, pos) if argc else ()
            pos += argc * 2
            out.append(_format_tag(cmd, args))
        else:
            text_bytes.append(chunk[pos])
            pos += 1
    flush_text()
    return "".join(out)


def _format_tag(cmd: int, args: tuple[int, ...]) -> str:
    if cmd == 0x00 and not args:
        return "{end}"
    if cmd == 0x01 and not args:
        return "{nl}"
    if cmd == 0x04 and not args:
        return "{page}"
    if cmd == 0x06 and not args:
        return "{choice}"
    if cmd == 0x0E and not args:
        return "{/choice}"
    if cmd == 0x02 and len(args) == 1:
        return f"{{wait:{args[0]}}}"
    if cmd == 0x03 and len(args) == 1:
        return f"{{pause:{args[0]}}}"
    if cmd == 0x08 and len(args) == 1:
        return f"{{color:{args[0]}}}"
    if not args:
        return f"{{cmd:{cmd}}}"
    return f"{{cmd:{cmd}:" + ",".join(str(a) for a in args) + "}"


def _tokenize_tagged(text: str) -> list[tuple[str, object]]:
    """Parses escaped braces (`{{` / `}}`) and `{tag[:args]}` tokens cleanly."""
    tokens: list[tuple[str, object]] = []
    lit: list[str] = []
    i = 0
    n = len(text)
    while i < n:
        ch = text[i]
        if ch == "{":
            if i + 1 < n and text[i + 1] == "{":
                lit.append("{")
                i += 2
                continue
            close = text.find("}", i + 1)
            if close == -1:
                raise ValueError(f"unclosed tag brace near: {text[i:i+20]!r}")
            if lit:
                tokens.append(("text", "".join(lit)))
                lit.clear()
            body = text[i + 1 : close]
            tokens.append(("tag", body))
            i = close + 1
        elif ch == "}":
            if i + 1 < n and text[i + 1] == "}":
                lit.append("}")
                i += 2
                continue
            raise ValueError(f"stray closing brace near: {text[max(0, i-10):i+10]!r}")
        else:
            lit.append(ch)
            i += 1
    if lit:
        tokens.append(("text", "".join(lit)))
    return tokens


def _parse_tag(body: str) -> tuple[str, int, tuple[int, ...]]:
    if ":" in body:
        name, rest = body.split(":", 1)
    else:
        name, rest = body, ""
    if name == "end":
        return ("cmd", 0x00, ())
    if name == "nl":
        return ("cmd", 0x01, ())
    if name == "page":
        return ("cmd", 0x04, ())
    if name == "choice":
        return ("cmd", 0x06, ())
    if name == "/choice":
        return ("cmd", 0x0E, ())
    if name == "/ruby":
        return ("cmd", 0x13, ())
    if name == "wait":
        return ("cmd", 0x02, (int(rest, 0),))
    if name == "pause":
        return ("cmd", 0x03, (int(rest, 0),))
    if name == "color":
        return ("cmd", 0x08, (int(rest, 0),))
    if name == "ruby":
        # Support unescaped literal text inside {ruby:...} (except escaped {{ / }}).
        return ("ruby", 0x12, (rest.replace("{{", "{").replace("}}", "}"),))
    if name == "cmd":
        parts = [p for p in rest.split(":") if p != ""]
        if not parts:
            raise ValueError("empty {cmd:...}")
        cmd = int(parts[0], 0)
        args = tuple(int(x, 0) for x in parts[1].split(",")) if len(parts) > 1 and parts[1] != "" else ()
        return ("cmd", cmd, args)
    raise ValueError(f"unknown tag {{{body}}}")


def _encode_slot0_utf16(text: str) -> bytes:
    buf = bytearray()
    for kind, val in _tokenize_tagged(text):
        if kind == "text":
            buf.extend(str(val).encode("utf-16-le"))
        else:
            tkind, cmd, args = _parse_tag(str(val))
            buf.extend(struct.pack("<HH", 0x007F, cmd))
            if tkind == "ruby":
                buf.extend(str(args[0]).encode("utf-16-le"))
                buf.extend(b"\x00\x00")
            else:
                if args:
                    buf.extend(struct.pack(f"<{len(args)}H", *args))
    return bytes(buf)


def _encode_utf8_slot(text: str) -> bytes:
    buf = bytearray()
    for kind, val in _tokenize_tagged(text):
        if kind == "text":
            buf.extend(str(val).encode("utf-8"))
        else:
            tkind, cmd, args = _parse_tag(str(val))
            if tkind == "ruby":
                raise ValueError("{ruby:...} is only supported in slot 0 (jp)")
            is_even = (len(buf) & 1) == 0
            buf.append(0x7F)
            if is_even:
                buf.append(0x00)
            buf.extend(struct.pack("<H", cmd))
            if args:
                buf.extend(struct.pack(f"<{len(args)}H", *args))
    return bytes(buf)


def unpack_kmsg(data: bytes) -> dict:
    if len(data) < 16 or data[:4] != KMSG_MAGIC:
        raise ValueError("not a KMSG file (bad magic or truncated header)")
    magic, version, count, unk = struct.unpack_from("<4s3I", data, 0)
    table_end = 16 + count * 84
    if table_end > len(data):
        raise ValueError("KMSG table exceeds file size")

    entries = []
    for i in range(count):
        base = 16 + i * 84
        msg_id = struct.unpack_from("<I", data, base)[0]
        pairs = struct.unpack_from("<20I", data, base + 4)
        langs: dict[str, str] = {}
        for slot in range(LANG_SLOTS):
            off, sz = pairs[slot * 2], pairs[slot * 2 + 1]
            if sz == 0:
                continue
            chunk = data[off : off + sz]
            key = SLOT_NAMES.get(slot, f"slot{slot}")
            langs[key] = _decode_slot0_utf16(chunk) if slot == 0 else _decode_utf8_slot(chunk)
        entries.append({"id": msg_id, "strings": langs})

    return {"format": "KMSG", "version": version, "unk": unk, "entries": entries}


def repack_kmsg(doc: dict) -> bytes:
    version = int(doc.get("version", 1))
    unk = int(doc.get("unk", 0))
    entries = doc["entries"]
    count = len(entries)

    header_and_table = bytearray(16 + count * 84)
    struct.pack_into("<4s3I", header_and_table, 0, KMSG_MAGIC, version, count, unk)

    blobs = bytearray()
    base_off = len(header_and_table)

    for i, entry in enumerate(entries):
        row_off = 16 + i * 84
        struct.pack_into("<I", header_and_table, row_off, int(entry["id"]))
        langs = entry["strings"]
        # Pack slots in ascending numeric index order to match original layout.
        indexed = []
        for k, text in langs.items():
            if k in NAME_TO_SLOT:
                slot = NAME_TO_SLOT[k]
            elif k.startswith("slot") and k[4:].isdigit():
                slot = int(k[4:])
            else:
                raise ValueError(f"unknown language key {k!r} in entry {entry['id']}")
            indexed.append((slot, text))
        indexed.sort(key=lambda item: item[0])

        for slot, text in indexed:
            encoded = _encode_slot0_utf16(text) if slot == 0 else _encode_utf8_slot(text)
            while (base_off + len(blobs)) % 4 != 0:
                blobs.append(0)
            off = base_off + len(blobs)
            sz = len(encoded)
            blobs.extend(encoded)
            struct.pack_into("<2I", header_and_table, row_off + 4 + slot * 8, off, sz)

    while len(blobs) % 4 != 0:
        blobs.append(0)
    return bytes(header_and_table + blobs)


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description="Unpack/repack KQ9E KMSG files (all.kmsg, us.kmsg) <-> JSON.")
    sub = ap.add_subparsers(dest="cmd", required=True)

    p_un = sub.add_parser("unpack", help="Unpack .kmsg binary to UTF-8 JSON.")
    p_un.add_argument("input", type=Path)
    p_un.add_argument("output", type=Path)

    p_re = sub.add_parser("repack", help="Repack UTF-8 JSON to .kmsg binary.")
    p_re.add_argument("input", type=Path)
    p_re.add_argument("output", type=Path)

    p_chk = sub.add_parser("verify", help="Verify byte-for-byte unpack -> repack round-trip on a .kmsg file.")
    p_chk.add_argument("input", type=Path)

    args = ap.parse_args(argv)
    if args.cmd == "unpack":
        doc = unpack_kmsg(args.input.read_bytes())
        args.output.parent.mkdir(parents=True, exist_ok=True)
        args.output.write_text(json.dumps(doc, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
        print(f"Unpacked {len(doc['entries'])} messages -> {args.output}")
        return 0
    if args.cmd == "repack":
        doc = json.loads(args.input.read_text(encoding="utf-8"))
        out = repack_kmsg(doc)
        args.output.parent.mkdir(parents=True, exist_ok=True)
        args.output.write_bytes(out)
        print(f"Repacked {len(doc['entries'])} messages ({len(out)} bytes) -> {args.output}")
        return 0
    if args.cmd == "verify":
        raw = args.input.read_bytes()
        rebuilt = repack_kmsg(unpack_kmsg(raw))
        if rebuilt == raw:
            print(f"OK: byte-for-byte identical ({len(raw)} bytes)")
            return 0
        for idx in range(min(len(raw), len(rebuilt))):
            if raw[idx] != rebuilt[idx]:
                print(
                    f"MISMATCH at byte {idx} (0x{idx:x}): orig={len(raw)} B, rebuilt={len(rebuilt)} B",
                    file=sys.stderr,
                )
                return 1
        print(f"LENGTH MISMATCH: orig={len(raw)} B, rebuilt={len(rebuilt)} B", file=sys.stderr)
        return 1
    return 2


if __name__ == "__main__":
    raise SystemExit(main())
