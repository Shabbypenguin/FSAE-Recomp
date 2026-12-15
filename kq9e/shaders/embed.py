#!/usr/bin/env python3
"""embed.py NAME FILE: a C array of FILE's bytes named NAME (as xxd -i), on stdout."""
import sys
name, path = sys.argv[1], sys.argv[2]
data = open(path, "rb").read()
print(f"static const unsigned char {name}[] = {{")
for i in range(0, len(data), 16):
    print("  " + ", ".join(f"0x{b:02x}" for b in data[i:i + 16]) + ",")
print("};")
print(f"static const unsigned int {name}_len = {len(data)};")
