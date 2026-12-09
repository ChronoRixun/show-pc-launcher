"""Write small test ZIPs with WinZip AES entries and raw (legacy code page) names.

Standard library only: AES is implemented here for encryption (CTR mode needs no decryption), so
the feature checks can make password-protected mod packs without a third-party package. The output
follows the WinZip AE-1/AE-2 specification: PBKDF2-HMAC-SHA1 with 1000 iterations, AES-CTR with a
little-endian counter that starts at 1, and the first 10 bytes of an HMAC-SHA1 over the ciphertext.
Not for real secrets: the salt is fixed so the files are reproducible.
"""

import hashlib
import hmac
import struct
import zlib


def _sbox():
    def rotl(value, shift):
        return ((value << shift) | (value >> (8 - shift))) & 0xFF

    box = [0] * 256
    p = q = 1
    while True:
        p = (p ^ (p << 1) ^ (0x1B if p & 0x80 else 0)) & 0xFF
        q ^= q << 1
        q ^= q << 2
        q ^= q << 4
        q &= 0xFF
        if q & 0x80:
            q ^= 0x09
        box[p] = q ^ rotl(q, 1) ^ rotl(q, 2) ^ rotl(q, 3) ^ rotl(q, 4) ^ 0x63
        if p == 1:
            break
    box[0] = 0x63
    return box


SBOX = _sbox()


def _xtime(value):
    return ((value << 1) ^ (0x1B if value & 0x80 else 0)) & 0xFF


def _expand(key):
    words = len(key) // 4
    rounds = words + 6
    schedule = [list(key[4 * i:4 * i + 4]) for i in range(words)]
    rcon = 1
    for i in range(words, 4 * (rounds + 1)):
        word = list(schedule[i - 1])
        if i % words == 0:
            word = [SBOX[b] for b in word[1:] + word[:1]]
            word[0] ^= rcon
            rcon = _xtime(rcon)
        elif words > 6 and i % words == 4:
            word = [SBOX[b] for b in word]
        schedule.append([a ^ b for a, b in zip(schedule[i - words], word)])
    return [sum(schedule[4 * r:4 * r + 4], []) for r in range(rounds + 1)]


def encrypt_block(round_keys, block):
    state = [a ^ b for a, b in zip(block, round_keys[0])]
    for number in range(1, len(round_keys)):
        state = [SBOX[b] for b in state]
        state = [state[(i + 4 * (i % 4)) % 16] for i in range(16)]  # ShiftRows (column-major)
        if number != len(round_keys) - 1:
            mixed = []
            for column in range(4):
                a = state[4 * column:4 * column + 4]
                total = a[0] ^ a[1] ^ a[2] ^ a[3]
                mixed += [a[i] ^ total ^ _xtime(a[i] ^ a[(i + 1) % 4]) for i in range(4)]
            state = mixed
        state = [a ^ b for a, b in zip(state, round_keys[number])]
    return bytes(state)


def _ctr(key, data):
    round_keys = _expand(key)
    out = bytearray()
    for index in range(0, len(data), 16):
        counter = (index // 16 + 1).to_bytes(16, "little")
        pad = encrypt_block(round_keys, counter)
        out += bytes(a ^ b for a, b in zip(data[index:index + 16], pad))
    return bytes(out)


def _deflate(data):
    compressor = zlib.compressobj(9, zlib.DEFLATED, -15)
    return compressor.compress(data) + compressor.flush()


def entry(name, data, *, password=None, strength=3, version=2, method=8, flags=0, seed=7):
    """One ZIP entry. `name` is the stored bytes (str is written as UTF-8 with the UTF-8 flag)."""
    if isinstance(name, str):
        name, flags = name.encode("utf-8"), flags | 0x800
    crc = zlib.crc32(data)
    body = _deflate(data) if method == 8 else data
    extra = b""
    if password is not None:
        salt_size, key_size = 4 * strength + 4, 8 * strength + 8
        salt = bytes((seed + 31 * i) & 0xFF for i in range(salt_size))
        derived = hashlib.pbkdf2_hmac("sha1", password.encode("utf-8"), salt, 1000, 2 * key_size + 2)
        cipher = _ctr(derived[:key_size], body)
        mac = hmac.new(derived[key_size:2 * key_size], cipher, hashlib.sha1).digest()[:10]
        body = salt + derived[2 * key_size:] + cipher + mac
        extra = struct.pack("<HHH2sBH", 0x9901, 7, version, b"AE", strength, method)
        flags |= 1
        crc = crc if version == 1 else 0
        method = 99
    return {"name": name, "body": body, "flags": flags, "method": method, "crc": crc, "size": len(data), "extra": extra}


def zip_bytes(entries):
    out = bytearray()
    central = bytearray()
    for item in entries:
        offset = len(out)
        needed = 51 if item["method"] == 99 else 20
        fields = (needed, item["flags"], item["method"], 0, 0x21, item["crc"], len(item["body"]), item["size"],
                  len(item["name"]), len(item["extra"]))
        out += struct.pack("<IHHHHHIIIHH", 0x04034B50, *fields) + item["name"] + item["extra"] + item["body"]
        attributes = 0x10 if item["name"].endswith(b"/") else 0x20
        central += struct.pack("<IH", 0x02014B50, 20) + struct.pack("<HHHHHIIIHH", *fields)
        central += struct.pack("<HHHII", 0, 0, 0, attributes, offset) + item["name"] + item["extra"]
    directory = len(out)
    out += central
    out += struct.pack("<IHHHHIIH", 0x06054B50, 0, 0, len(entries), len(entries), len(central), directory, 0)
    return bytes(out)


def self_test():
    # FIPS-197 appendix C vectors.
    plain = bytes.fromhex("00112233445566778899aabbccddeeff")
    for key, expected in (("000102030405060708090a0b0c0d0e0f", "69c4e0d86a7b0430d8cdb78070b4c55a"),
                          ("000102030405060708090a0b0c0d0e0f1011121314151617", "dda97ca4864cdfe06eaf70a0ec0d7191"),
                          ("000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f",
                           "8ea2b7ca516745bfeafc49904b496089")):
        assert encrypt_block(_expand(bytes.fromhex(key)), plain).hex() == expected, key


if __name__ == "__main__":
    self_test()
    print("ok")
