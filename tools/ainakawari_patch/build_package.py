"""Package only the reversible language-unlock tool; never bundle host adapters."""
import argparse
import hashlib
import json
from pathlib import Path
import zipfile


def build(output, license_path):
    payload = Path(__file__).resolve().parent
    if output.exists() or output.with_suffix(output.suffix + '.sha256').exists():
        raise FileExistsError('Preserve the existing package; select a new output filename.')
    files = {name: (payload / name).read_bytes() for name in ('install.py', 'README.md')}
    files['AINakawari-LICENSE.txt'] = license_path.read_bytes()
    files['SHA256.json'] = (json.dumps({name: hashlib.sha256(data).hexdigest()
                                      for name, data in sorted(files.items())}, indent=2) + '\n').encode('utf-8')
    output.parent.mkdir(parents=True, exist_ok=True)
    with zipfile.ZipFile(output, 'x', zipfile.ZIP_DEFLATED, compresslevel=9) as archive:
        for name, data in files.items():
            archive.writestr(name, data)
    with zipfile.ZipFile(output) as archive:
        if archive.testzip() is not None:
            raise RuntimeError('Package CRC verification failed.')
        for name, data in files.items():
            if archive.read(name) != data:
                raise RuntimeError(f'Package verification failed: {name}')
    digest = hashlib.sha256(output.read_bytes()).hexdigest()
    output.with_suffix(output.suffix + '.sha256').write_text(
        f'{digest}  {output.name}\n', encoding='ascii')
    return {'file': str(output.resolve()), 'sha256': digest, 'files': sorted(files),
            'bytes': output.stat().st_size}


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--output', required=True, type=Path)
    parser.add_argument('--license', type=Path,
                        default=Path(__file__).resolve().parents[3] / 'refs/MMD-AINakawari/LICENSE')
    options = parser.parse_args()
    print(json.dumps(build(options.output, options.license), ensure_ascii=False))
