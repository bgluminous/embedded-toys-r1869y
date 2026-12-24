"""Compress one Web Failsafe asset to stdout for the U-Boot build."""
import argparse
from pathlib import Path
import subprocess
import sys

import minify_html
import zopfli.gzip


def pack(src, terser=None):
    data = src.read_text(encoding='utf-8')
    if src.suffix == '.js' and terser:
        # Keep the three globals called from index.html's inline handlers.
        payload = subprocess.check_output([
            'node', terser, '--ecma', '2019', '-c', 'passes=2',
            '-m', 'toplevel,reserved=[$,backup,loadParts]',
        ], input=data.encode()).strip()
    else:
        tag = {'.js': 'script', '.css': 'style'}.get(src.suffix)
        if tag:
            data = f'<{tag}>{data}</{tag}>'
        data = minify_html.minify(data, minify_css=True, minify_js=True)
        if tag:
            assert data.startswith(f'<{tag}>') and data.endswith(f'</{tag}>')
            data = data[len(tag)+2:-len(tag)-3]
        payload = data.encode()
    return zopfli.gzip.compress(payload, numiterations=80)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--terser', type=Path, help='optional path to terser/bin/terser')
    parser.add_argument('src', type=Path)
    args = parser.parse_args()
    sys.stdout.buffer.write(pack(args.src, args.terser))
