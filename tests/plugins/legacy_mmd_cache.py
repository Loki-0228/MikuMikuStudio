"""Path checks shared by legacy MMD plugin fixtures."""
from pathlib import Path
import re


CACHE = Path('cache/m')
MME_CACHE = Path('cache/e')
# Only one bit occupies the final Base32 digit of a SHA-256 digest.
_CACHE_KEY = re.compile('[a-z2-7]{51}[aq]')


def utf16_length(path):
    return len(str(path).encode('utf-16-le')) // 2


def cache_shape(root, name):
    return root / CACHE / ('a' * 52) / name


def is_mme_generation(root, directory):
    return directory.parent == root / MME_CACHE and bool(_CACHE_KEY.fullmatch(directory.name))


def cached_modules(root, name, cache=CACHE):
    matches = list((root / cache).glob('*/' + name))
    for path in matches:
        if not _CACHE_KEY.fullmatch(path.parent.name):
            raise AssertionError(f'Unexpected legacy cache key: {path.parent.name}')
    return matches
