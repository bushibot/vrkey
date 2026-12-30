#!/usr/bin/env python3
"""Catch calls to functions that do not exist. `node --check` only finds
syntax errors, which is how a missing paintSwatch() shipped."""
import re, sys

BUILTIN = set("""if for while switch catch return typeof function do else new delete void
Math JSON Object Array String Number Boolean Promise Date Error RegExp Map Set WeakMap
parseInt parseFloat isNaN isFinite encodeURI encodeURIComponent decodeURI decodeURIComponent
setTimeout setInterval clearTimeout clearInterval requestAnimationFrame cancelAnimationFrame
fetch alert console document window navigator localStorage performance Float32Array
Uint8Array Int32Array Uint16Array DataView ArrayBuffer Symbol Proxy Reflect BigInt
queueMicrotask structuredClone atob btoa URL URLSearchParams Image await of in instanceof
XRWebGLLayer XRRigidTransform Gamepad WebGLRenderingContext
TextEncoder TextDecoder Response Request Headers Blob FileReader
report""".split())

bad = 0
for path in sys.argv[1:]:
    src = open(path).read()
    # strip comments and template/string literals so their text is not scanned
    body = re.sub(r'/\*.*?\*/', ' ', src, flags=re.S)
    body = re.sub(r'(?m)//.*$', ' ', body)
    body = re.sub(r'`(?:\\.|[^`\\])*`', '``', body, flags=re.S)
    body = re.sub(r'"(?:\\.|[^"\\])*"', '""', body)
    body = re.sub(r"'(?:\\.|[^'\\])*'", "''", body)

    declared = set(re.findall(r'\bfunction\s+([A-Za-z_$][\w$]*)', body))
    declared |= set(re.findall(r'\b(?:const|let|var)\s+([A-Za-z_$][\w$]*)', body))
    declared |= set(re.findall(r'\b(?:const|let|var)\s*\{([^}]*)\}', body)
                    and [n.strip().split(':')[-1].strip()
                         for g in re.findall(r'\b(?:const|let|var)\s*\{([^}]*)\}', body)
                         for n in g.split(',') if n.strip()])
    declared |= set(re.findall(r'\bfunction\s*\(([^)]*)\)', body)
                    and [p.strip().lstrip('.') for g in re.findall(r'\(([^()]*)\)\s*=>', body)
                         for p in g.split(',') if p.strip()])
    declared |= set(re.findall(r'\b([A-Za-z_$][\w$]*)\s*=>', body))
    declared |= set(re.findall(r'\bcatch\s*\(\s*([A-Za-z_$][\w$]*)', body))
    declared |= set(re.findall(r'\bfor\s*\(\s*(?:const|let|var)\s+([A-Za-z_$][\w$]*)', body))

    called = set()
    for m in re.finditer(r'(?<![.\w$])([A-Za-z_$][\w$]*)\s*\(', body):
        called.add(m.group(1))

    missing = sorted(n for n in called - declared - BUILTIN
                     if not n.isupper() and not re.match(r'^(VRUI|UIAPI)$', n))
    if missing:
        print(f'{path}: calls with no definition in this file: ' + ', '.join(missing))
        bad += len(missing)
print('checkrefs: clean' if not bad else f'checkrefs: {bad} suspect call(s)')
sys.exit(1 if bad else 0)
