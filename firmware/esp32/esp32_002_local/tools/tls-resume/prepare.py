"""Apply the project patch to exact SDK files in a private build directory."""
from hashlib import sha256
from pathlib import Path
import shutil
import subprocess
import sys

SOURCE_HASHES = {'esp-tls/esp_tls_mbedtls.c': '5893293732ba4a73990bb9beb048fdf95e9c8931cb8f6acb43fde46590c54735', 'tcp_transport/transport_ssl.c': '1b9e42e556f8ef85d441950d0487eca77a8e9bde8293d7f0332f0826f08f6bde'}

sdk, dest = map(Path, sys.argv[1:])
for name, expected in SOURCE_HASHES.items():
    source = sdk / 'components' / name
    if sha256(source.read_bytes()).hexdigest() != expected:
        raise SystemExit(f'Unsupported ESP-IDF source: {name}')
    target = dest / name
    target.parent.mkdir(parents=True, exist_ok=True)
    shutil.copyfile(source, target)
subprocess.run(['patch', '-s', '-F', '0', '-p1', '-i',
                str(Path(__file__).with_name('idf-5.5.6.patch').resolve())], cwd=dest, check=True)
