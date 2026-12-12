"""Install the pinned host-only contract validator in a project environment."""
import json
from pathlib import Path
import subprocess
import sys
import venv

ROOT = Path(__file__).resolve().parent.parent
PYTHON = ROOT / '.toolchain/contract-python/bin/python'


def setup():
    wanted = dict(line.split('==') for line in (ROOT/'contract/requirements.txt').read_text().splitlines() if line)
    if not PYTHON.exists():
        venv.create(PYTHON.parent.parent, with_pip=True)
    check = subprocess.run([str(PYTHON), '-c',
        'import importlib.metadata,json; print(json.dumps({d.metadata["Name"].lower():d.version for d in importlib.metadata.distributions()}))'],
        check=True, capture_output=True, text=True)
    versions = json.loads(check.stdout)
    if any(versions.get(name) != version for name, version in wanted.items()):
        subprocess.run([str(PYTHON), '-m', 'pip', 'install', '-r', str(ROOT/'contract/requirements.txt')], check=True)


if __name__ == '__main__':
    setup()
