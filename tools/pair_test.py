#!/usr/bin/env python3
"""Pairing test bench: speaks just enough of Steam's Remote Play LAN protocol to
find a host and send it a device authorization (PIN pairing) request.

It exists to try variations of the pairing ticket against a real Steam client
from a PC, which is much quicker than rebuilding and reinstalling on the Vita.

    pip install pycryptodome
    python pair_test.py --host 192.168.1.10 --pin 1234 --variant ihslib

The script uses its own throwaway device identity (written next to --state).
"""
import argparse
import base64
import hashlib
import json
import os
import secrets
import socket
import struct
import sys
import time

from Crypto.Cipher import AES, PKCS1_OAEP
from Crypto.PublicKey import RSA

MAGIC = bytes([0xff, 0xff, 0xff, 0xff, 0x21, 0x4c, 0x5f, 0xa0])
PORT = 27036

MSG_DISCOVERY = 0
MSG_STATUS = 1
MSG_AUTH_REQUEST = 3
MSG_AUTH_RESPONSE = 4
MSG_AUTH_CONFIRMED = 14

AUTH_RESULTS = ["Success", "Denied", "NotLoggedIn", "Offline", "Busy", "InProgress", "TimedOut", "Failed",
                "Canceled"]

# Steam's key escrow public key for the public universe (same as ihslib's pubkeys.h)
PUBKEY_PUBLIC = base64.b64decode(
    "MIIBIDANBgkqhkiG9w0BAQEFAAOCAQ0AMIIBCAKCAQEAx7iQLqQkm17hJPpGiOpb/QJHtQpi"
    "Kk2pm1zomiuqs3S4bwOroZ+mX9yGys5GpE61q0IaadEDeMO4ZyPfwjlb6kqznauRJ2Hj40Or"
    "mCSwRW5X2rre/aTRwcerKF5kfbEYi8z47+WKdZXM3TGEXAz3W4q0snB9IY721GoRXQhfzHVK"
    "dcUN2NAYk2z16WQsZkVjfsO1CUgRuc7tsX0jR4HOVEXC3bOKeHyVhRIWfXovPzR5rCchqt2Y"
    "EZ7oMvMhxinGVyQ0okL1r/UTB87aCCMu9WRg1PGRyPSISj4qFDYXEAxDz1WtH8fHBSB9hoaX"
    "zJsj3u1GB2MvfqVNSYmDPckg5wIBEQ==")


# X25519 (RFC 7748), so the script needs nothing beyond pycryptodome

P25519 = 2 ** 255 - 19


def x25519(scalar, point):
    k = bytearray(scalar)
    k[0] &= 248
    k[31] = (k[31] & 127) | 64
    k = int.from_bytes(k, "little")
    u = int.from_bytes(point, "little") & ((1 << 255) - 1)
    x1, x2, z2, x3, z3, swap = u, 1, 0, u, 1, 0
    for t in reversed(range(255)):
        bit = (k >> t) & 1
        swap ^= bit
        if swap:
            x2, x3, z2, z3 = x3, x2, z3, z2
        swap = bit
        a, b = (x2 + z2) % P25519, (x2 - z2) % P25519
        aa, bb = a * a % P25519, b * b % P25519
        e = (aa - bb) % P25519
        c, d = (x3 + z3) % P25519, (x3 - z3) % P25519
        da, cb = d * a % P25519, c * b % P25519
        x3 = (da + cb) ** 2 % P25519
        z3 = x1 * (da - cb) ** 2 % P25519
        x2 = aa * bb % P25519
        z2 = e * (aa + 121665 * e) % P25519
    if swap:
        x2, x3, z2, z3 = x3, x2, z3, z2
    return (x2 * pow(z2, P25519 - 2, P25519) % P25519).to_bytes(32, "little")


def xor(a, b):
    return bytes(x ^ y for x, y in zip(a, b))


# Minimal protobuf wire format

def varint(value):
    out = bytearray()
    while True:
        byte = value & 0x7f
        value >>= 7
        if value:
            out.append(byte | 0x80)
        else:
            out.append(byte)
            return bytes(out)


def field_varint(number, value):
    return varint(number << 3) + varint(value)


def field_bytes(number, value):
    if isinstance(value, str):
        value = value.encode("utf-8")
    return varint(number << 3 | 2) + varint(len(value)) + value


def parse(data):
    """Returns {field number: [values]}; varints as int, length-delimited as bytes."""
    fields, pos = {}, 0
    while pos < len(data):
        key, shift = 0, 0
        while True:
            byte = data[pos]
            pos += 1
            key |= (byte & 0x7f) << shift
            shift += 7
            if not byte & 0x80:
                break
        number, wire = key >> 3, key & 7
        if wire == 0:
            value, shift = 0, 0
            while True:
                byte = data[pos]
                pos += 1
                value |= (byte & 0x7f) << shift
                shift += 7
                if not byte & 0x80:
                    break
        elif wire == 1:
            value = struct.unpack_from("<Q", data, pos)[0]
            pos += 8
        elif wire == 2:
            length, shift = 0, 0
            while True:
                byte = data[pos]
                pos += 1
                length |= (byte & 0x7f) << shift
                shift += 7
                if not byte & 0x80:
                    break
            value = data[pos:pos + length]
            pos += length
        elif wire == 5:
            value = struct.unpack_from("<I", data, pos)[0]
            pos += 4
        else:
            raise ValueError("unsupported wire type %d" % wire)
        fields.setdefault(number, []).append(value)
    return fields


# Packets

def packet(client_id, msg_type, payload):
    header = field_varint(1, client_id) + field_varint(2, msg_type)
    return MAGIC + struct.pack("<I", len(header)) + header + struct.pack("<I", len(payload)) + payload


def unpack(data):
    if len(data) < 16 or data[:8] != MAGIC:
        return None
    header_len = struct.unpack_from("<I", data, 8)[0]
    header = parse(data[12:12 + header_len])
    pos = 12 + header_len
    payload_len = struct.unpack_from("<I", data, pos)[0]
    payload = data[pos + 4:pos + 4 + payload_len]
    return header, payload


def symmetric_encrypt(plaintext, key):
    iv = secrets.token_bytes(16)
    pad = 16 - len(plaintext) % 16
    encrypted = AES.new(key, AES.MODE_CBC, iv).encrypt(plaintext + bytes([pad]) * pad)
    return AES.new(key, AES.MODE_ECB).encrypt(iv) + encrypted


def symmetric_decrypt(encrypted, key):
    iv = AES.new(key, AES.MODE_ECB).decrypt(encrypted[:16])
    plain = AES.new(key, AES.MODE_CBC, iv).decrypt(encrypted[16:])
    return plain[:-plain[-1]]


def ticket(variant, device_id, secret_key, pin, name, status):
    out = field_bytes(1, pin) + field_varint(2, device_id) + field_bytes(3, secret_key)
    if "timestamp" in variant:
        out += field_varint(4, int(time.time()))
    if "hosttime" in variant:
        out += field_varint(4, status.get(12, [0])[0])
    out += field_varint(5, 0) + field_bytes(6, name)
    if "model" in variant:
        out += field_bytes(7, "1234") + field_bytes(8, "A1B2C3D4E5") + field_varint(9, 123456)
    return out


def load_identity(path):
    if os.path.exists(path):
        with open(path) as f:
            state = json.load(f)
    else:
        state = {"device_id": secrets.randbits(63), "secret_key": secrets.token_hex(32)}
        with open(path, "w") as f:
            json.dump(state, f)
    return state["device_id"], bytes.fromhex(state["secret_key"])


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--host", required=True, help="IP address of the PC running Steam")
    parser.add_argument("--pin", default=None, help="4 digit PIN to pair with (random if omitted)")
    parser.add_argument("--variant", default="ihslib",
                        help="'+'-separated options: ihslib, kx (key exchange), model, timestamp, hosttime, requestid")
    parser.add_argument("--name", default="Pairing Test")
    parser.add_argument("--state", default="pair_test_identity.json")
    parser.add_argument("--timeout", type=int, default=150)
    args = parser.parse_args()

    variant = set(args.variant.split("+"))
    device_id, secret_key = load_identity(args.state)
    pin = args.pin or "%04u" % secrets.randbelow(10000)
    rsa = PKCS1_OAEP.new(RSA.import_key(PUBKEY_PUBLIC))

    sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    sock.settimeout(0.25)
    host = (args.host, PORT)

    # Discovery, to learn the host's universe and status
    status = None
    deadline = time.time() + 10
    while status is None and time.time() < deadline:
        sock.sendto(packet(device_id, MSG_DISCOVERY, field_varint(1, 0)), host)
        try:
            data, _ = sock.recvfrom(4096)
        except socket.timeout:
            continue
        parsed = unpack(data)
        if parsed and parsed[0].get(2, [0])[0] == MSG_STATUS:
            status = parse(parsed[1])
    if status is None:
        print("RESULT: no answer to discovery from %s" % args.host, flush=True)
        return 2
    print("Host %s, universe %d, steam_version %s, users %d" % (
        status.get(4, [b"?"])[0].decode("utf-8", "replace"), status.get(11, [0])[0], status.get(25, ["?"])[0],
        len(status.get(9, []))), flush=True)
    print("Variant %s, device ID %d, PIN %s" % ("+".join(sorted(variant)), device_id, pin), flush=True)

    request_id = secrets.randbits(31)
    # Key exchange pairing (current Steam): X25519 public keys masked with SHA-256 of the PIN
    pin_hash = hashlib.sha256(pin.encode()).digest()
    private_key = secrets.token_bytes(32)
    public_key = x25519(private_key, (9).to_bytes(32, "little"))
    start = time.time()
    last_send = 0.0
    last_result = None
    while time.time() - start < args.timeout:
        now = time.time()
        if now - last_send >= 1.0:
            last_send = now
            plain = ticket(variant, device_id, secret_key, pin, args.name, status)
            request = (field_bytes(1, symmetric_encrypt(struct.pack("<Q", device_id), secret_key)) +
                       field_bytes(2, args.name) + field_bytes(3, rsa.encrypt(plain)))
            if "kx" in variant:
                request += field_bytes(4, xor(public_key, pin_hash))
            if "requestid" in variant or "kx" in variant:
                request += field_varint(5, request_id)
            sock.sendto(packet(device_id, MSG_AUTH_REQUEST, request), host)
        try:
            data, _ = sock.recvfrom(4096)
        except socket.timeout:
            continue
        parsed = unpack(data)
        if not parsed or parsed[0].get(2, [0])[0] != MSG_AUTH_RESPONSE:
            continue
        response = parse(parsed[1])
        result = response.get(1, [0])[0]
        if 3 in response:
            # The host sent its half of the key exchange, and proves it by encrypting our device ID
            secret = hashlib.sha256(x25519(private_key, xor(response[3][0], pin_hash))).digest()
            try:
                token = symmetric_decrypt(response[4][0], secret)
                ok = len(token) == 8 and struct.unpack("<Q", token)[0] == device_id
            except Exception:
                token, ok = b"", False
            print("Host auth_key %d bytes, device_token %d bytes, decrypted token %s (expected %s)" % (
                len(response[3][0]), len(response.get(4, [b""])[0]), token.hex(),
                struct.pack("<Q", device_id).hex()), flush=True)
            sock.sendto(packet(device_id, MSG_AUTH_CONFIRMED, field_varint(1, 0 if ok else 1)), host)
            print("RESULT: key exchange %s (host result %d, steamid %s)" % (
                "SUCCEEDED" if ok else "FAILED: host token does not match", result, response.get(2, ["?"])[0]),
                  flush=True)
            return 0 if ok else 1
        name = AUTH_RESULTS[result] if result < len(AUTH_RESULTS) else str(result)
        if result != last_result:
            print("Host answered: %s" % name, flush=True)
            last_result = result
        if result != 5:
            print("RESULT: %s (variant %s) fields=%s" % (name, "+".join(sorted(variant)), sorted(response.keys())),
                  flush=True)
            return 0 if result == 0 else 1
    print("RESULT: timed out waiting for the PIN to be entered", flush=True)
    return 3


if __name__ == "__main__":
    sys.exit(main())
