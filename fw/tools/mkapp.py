"""Wrap a raw firmware binary in the app image header MLO expects.

usage: python3 -I mkapp.py IN.bin OUT_APP

Header: payload size and load address, both little-endian u32 (MLO checks
the size; the payload is copied to the load address and entered there).
The image check block ends the payload (link.ld sizes it to the image):
each 512-byte sector's CRC-32, then a fixed 16908-byte tail: "AMCK", zeros,
a copy of sector 0 and a 16-byte trailer (magic, sectors, block bytes,
CRC-32 of everything before that word). The firmware checks it at boot; Load
Software finds it from the end of the file (2026.4.0's finds the "AMCK").
"""
import struct
import sys
import zlib

LOAD_ADDRESS = 0x80000000
TRAILER_MAGIC = 0x31544d41  # "AMT1"
SECTOR = 512
TRAILER = 16
TAIL = 16908
LEGACY_MAGIC = 0x4b434d41  # "AMCK"

payload = bytearray(open(sys.argv[1], 'rb').read())
if len(payload) < TAIL:
    sys.exit('mkapp.py: payload too short for an image check block')
magic, sectors, block_bytes, _ = struct.unpack_from('<4I', payload, len(payload) - TRAILER)
body = len(payload) - block_bytes
if magic != TRAILER_MAGIC or not 0 < block_bytes <= len(payload) \
        or block_bytes != 4 * sectors + TAIL or sectors != (body + SECTOR - 1) // SECTOR \
        or struct.unpack_from('<I', payload, len(payload) - TAIL)[0] != LEGACY_MAGIC:
    sys.exit('mkapp.py: image check trailer missing or inconsistent (is .imagecheck last in link.ld?)')
for i in range(sectors):
    struct.pack_into('<I', payload, body + 4 * i, zlib.crc32(payload[i * SECTOR:min((i + 1) * SECTOR, body)]))
at = len(payload) - TRAILER - SECTOR
payload[at:at + SECTOR] = payload[:SECTOR]
struct.pack_into('<I', payload, len(payload) - 4, zlib.crc32(payload[:-4]))
open(sys.argv[2], 'wb').write(struct.pack('<II', len(payload), LOAD_ADDRESS) + payload)
print(f'{sys.argv[2]}: {len(payload)} bytes at {LOAD_ADDRESS:#x}, {sectors} sectors checked')
