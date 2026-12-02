import argparse
import hashlib
import json
import mmap
import pathlib
import struct
import zlib

parser = argparse.ArgumentParser()
parser.add_argument('exe', type=pathlib.Path)
parser.add_argument('assembly', type=pathlib.Path)
parser.add_argument('--output', type=pathlib.Path, required=True)
args = parser.parse_args()
signature = bytes.fromhex('8b1202b96a612038727b930214d7a03213f5b9e6efae3318ee3b2dce24b36aae')


def read_string(stream):
    size = 0
    for shift in range(0, 35, 7):
        byte = stream.read(1)[0]
        size |= (byte & 127) << shift
        if byte < 128:
            if size > 4096:
                raise ValueError('Invalid bundle path length')
            return stream.read(size).decode('utf-8')
    raise ValueError('Invalid string length')


with args.exe.open('rb') as stream:
    with mmap.mmap(stream.fileno(), 0, access=mmap.ACCESS_READ) as mapped:
        marker = mapped.find(signature)
        if marker < 8:
            raise ValueError('Not a .NET single-file bundle')
        offset = struct.unpack_from('<q', mapped, marker - 8)[0]
    stream.seek(offset)
    major, minor, count = struct.unpack('<IIi', stream.read(12))
    if major != 6 or not 0 < count < 10000:
        raise ValueError('Unsupported bundle header')
    identifier = read_string(stream)
    stream.read(40)
    entries = []
    for _ in range(count):
        start, size, compressed, kind = struct.unpack('<qqqB', stream.read(25))
        name = read_string(stream)
        if start < 0 or size < 0 or compressed < 0 or start + (compressed or size) > offset:
            raise ValueError('Invalid bundle entry bounds')
        entries.append((name, start, size, compressed))
    matches = [e for e in entries if e[0] == args.assembly.name]
    if len(matches) != 1:
        raise ValueError('Missing or duplicate installer assembly')
    name, start, size, compressed = matches[0]
    stream.seek(start)
    data = stream.read(compressed or size)
    if compressed:
        data = zlib.decompress(data, -15)
    if len(data) != size:
        raise ValueError('Incorrect extracted assembly size')
    packed_hash = hashlib.sha256(data).hexdigest()
with args.assembly.open('rb') as stream:
    source_hash = hashlib.file_digest(stream, 'sha256').hexdigest()
if packed_hash != source_hash:
    raise ValueError('Bundled installer assembly does not match build output')
result = {'bundleVersion': f'{major}.{minor}', 'bundleId': identifier,
          'assembly': name, 'sha256': packed_hash, 'matching': True}
args.output.write_text(json.dumps(result, indent=2), encoding='utf-8')
print(json.dumps(result))
