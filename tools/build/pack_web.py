#!/usr/bin/env python3
"""Build a flat webd update ZIP. Reading a matching ZIP needs only stdlib."""
import argparse
import hashlib
from pathlib import Path
import subprocess
from zipfile import ZipFile, ZipInfo, ZIP_DEFLATED

BUILD = Path(__file__).resolve().parent
ROOT = BUILD.parent.parent
WEB = ROOT / "src" / "web"
PACKAGE = ROOT / "resources" / "prebuilt" / "plugin-web.zip"


def sources():
    return {p.name: p.read_bytes() for p in sorted(WEB.iterdir()) if p.is_file()}


def fingerprint(files):
    h = hashlib.sha256()
    for name, data in sorted(files.items()):
        h.update(name.encode() + b'\0' + hashlib.sha256(data).digest())
    return b'R1869Y-web-v1 ' + h.hexdigest().encode()


def assets():
    """Never use stale prebuilt files after a local edit."""
    files = sources()
    if PACKAGE.exists():
        with ZipFile(PACKAGE) as z:
            if z.comment == fingerprint(files) and sorted(z.namelist()) == sorted(files):
                return {name: z.read(name) for name in files}
    print("Web sources changed or no ZIP available. Using source files.")
    return files


def build(terser):
    import minify_html

    files = sources()
    bundle = {}
    for name, data in files.items():
        if name == 'app.js':
            data = subprocess.check_output(
                ['node', terser, '--ecma', '2020', '-c', 'passes=2,toplevel', '-m', 'toplevel'],
                input=data).strip()
        elif name == 'index.html':
            data = minify_html.minify(data.decode()).encode()
        elif name == 'style.css':
            css = minify_html.minify('<style>' + data.decode() + '</style>', minify_css=True)
            if not css.startswith('<style>') or not css.endswith('</style>'):
                raise ValueError("Invalid CSS output")
            data = css[7:-8].encode()
        if not data:
            raise ValueError('Empty asset: ' + name)
        bundle[name] = data
        print(f'{name}: {len(data)} bytes')

    tmp = PACKAGE.with_suffix('.zip.tmp')
    with ZipFile(tmp, 'w') as z:
        z.comment = fingerprint(files)
        for name, data in bundle.items():
            entry = ZipInfo(name)
            entry.create_system = 3
            entry.external_attr = 0o100644 << 16
            z.writestr(entry, data, compress_type=ZIP_DEFLATED, compresslevel=9)
    tmp.replace(PACKAGE)
    if assets() != bundle:
        raise ValueError('Web bundle verification failed')
    print(f'{sum(map(len, bundle.values()))} bytes installed, {PACKAGE.stat().st_size} bytes zipped')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--terser', type=Path,
                        default=BUILD / 'node_modules/terser/bin/terser',
                        help='path to the Terser Node CLI')
    build(parser.parse_args().terser.resolve())
