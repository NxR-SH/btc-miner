#!/usr/bin/env python3
"""Fake Stratum V1 pool for end-to-end miner validation.

Speaks enough Stratum for btcminer (configure / subscribe / authorize /
notify / submit), grants version rolling, uses a very low difficulty so
shares appear within seconds, and independently re-verifies every submitted
share: it rebuilds the 80-byte header from the submitted fields (coinbase ->
merkle root, stratum prevhash word order, BIP320 version bits) and checks
sha256d(header) against its own target.

Usage:  python tests/fake_pool.py [port]
Then:   btcminer --pool 127.0.0.1:<port> --user test --no-gpu
Expect: "share accepted" in the miner log and "ACCEPTED" here.
Exit code of this script: 0 when at least one share was accepted.
"""

import hashlib
import json
import socket
import ssl
import struct
import sys
import threading
import time

DIFF1_TARGET = 0x00000000FFFF0000000000000000000000000000000000000000000000000000
DIFFICULTY = 0.001          # a share every ~4.3e6 hashes (seconds)
VERSION = 0x20000000
NTIME = 0x6B2F8E2C
NBITS = 0x1D00FFFF
BIP320_MASK = 0x1FFFE000
JOB_ID = "deadbeef00000001"
EXTRANONCE1 = "11223344"    # 4 bytes
EXTRANONCE2_SIZE = 4
CB1 = "01000000010000000000000000000000000000000000000000000000000000000000000000ffffffff"
CB2 = "ffffffff0100f2052a010000001976a914000000000000000000000000000000000000000088ac00000000"
# Random-looking prevhash in HEADER order; the wire form is word-swapped.
PREV_HASH = bytes(range(32))

accepted_count = 0
lock = threading.Lock()


def sha256d(data: bytes) -> bytes:
    return hashlib.sha256(hashlib.sha256(data).digest()).digest()


def to_wire_prevhash(header_order: bytes) -> str:
    """Stratum sends each 32-bit word byte-reversed."""
    out = bytearray(32)
    for w in range(8):
        out[w * 4:w * 4 + 4] = header_order[w * 4:w * 4 + 4][::-1]
    return out.hex()


def verify_share(params):
    """Rebuild the header from the submission and check it meets target."""
    # params: [user, job_id, extranonce2, ntime, nonce, (version_bits)]
    if len(params) < 5:
        return False, "wrong param count"
    _, job_id, en2, ntime_hex, nonce_hex = params[:5]
    if job_id != JOB_ID:
        return False, "unknown job"
    if len(en2) != EXTRANONCE2_SIZE * 2:
        return False, "bad extranonce2 length"

    version = VERSION
    if len(params) >= 6 and params[5]:
        version_bits = int(params[5], 16)
        version = (VERSION & ~BIP320_MASK) | (version_bits & BIP320_MASK)

    coinbase = bytes.fromhex(CB1) + bytes.fromhex(EXTRANONCE1) + \
        bytes.fromhex(en2) + bytes.fromhex(CB2)
    root = sha256d(coinbase)
    # (no merkle branch in this fixture)

    header = struct.pack("<I", version) + PREV_HASH + root + \
        struct.pack("<I", int(ntime_hex, 16)) + struct.pack("<I", NBITS) + \
        struct.pack("<I", int(nonce_hex, 16))
    digest = sha256d(header)
    value = int.from_bytes(digest, "big")
    target = int(DIFF1_TARGET / DIFFICULTY)
    ok = value <= target
    return ok, ("hash=%s target_ok=%s" % (digest.hex(), ok))


def handle_client(conn, addr):
    global accepted_count
    print("[pool] connection from %s:%d" % addr, flush=True)
    buf = b""
    authorized = False
    try:
        conn.settimeout(60)
        while True:
            data = conn.recv(4096)
            if not data:
                break
            buf += data
            while b"\n" in buf:
                line, buf = buf.split(b"\n", 1)
                line = line.strip()
                if not line:
                    continue
                try:
                    msg = json.loads(line)
                except json.JSONDecodeError:
                    print("[pool] unparsable: %r" % line, flush=True)
                    continue
                method = msg.get("method")
                mid = msg.get("id")
                print("[pool] >> %s" % line.decode(), flush=True)

                if method == "mining.configure":
                    reply = {"id": mid, "error": None, "result": {
                        "version-rolling": True,
                        "version-rolling.mask": "%08x" % BIP320_MASK}}
                    conn.sendall((json.dumps(reply) + "\n").encode())
                elif method == "mining.subscribe":
                    reply = {"id": mid, "error": None, "result": [
                        [["mining.notify", "sub0"]], EXTRANONCE1,
                        EXTRANONCE2_SIZE]}
                    conn.sendall((json.dumps(reply) + "\n").encode())
                elif method == "mining.authorize":
                    authorized = True
                    reply = {"id": mid, "error": None, "result": True}
                    conn.sendall((json.dumps(reply) + "\n").encode())
                    # Push difficulty + job right after authorization.
                    conn.sendall((json.dumps(
                        {"id": None, "method": "mining.set_difficulty",
                         "params": [DIFFICULTY]}) + "\n").encode())
                    notify = {"id": None, "method": "mining.notify", "params": [
                        JOB_ID, to_wire_prevhash(PREV_HASH), CB1, CB2, [],
                        "%08x" % VERSION, "%08x" % NBITS, "%08x" % NTIME, True]}
                    conn.sendall((json.dumps(notify) + "\n").encode())
                elif method == "mining.submit":
                    ok, detail = verify_share(msg.get("params", []))
                    with lock:
                        if ok:
                            accepted_count += 1
                        count = accepted_count
                    tag = "ACCEPTED" if ok else "REJECTED"
                    print("[pool] %s (#%d) %s" % (tag, count, detail),
                          flush=True)
                    reply = {"id": mid, "error": None, "result": ok}
                    conn.sendall((json.dumps(reply) + "\n").encode())
                elif mid is not None:
                    conn.sendall((json.dumps(
                        {"id": mid, "error": None, "result": True}) + "\n")
                        .encode())
    except (socket.timeout, ConnectionResetError, BrokenPipeError):
        pass
    finally:
        conn.close()
        print("[pool] connection closed (accepted so far: %d)" % accepted_count,
              flush=True)


def main():
    port = 3333
    min_accepted = 3
    tls_key = None
    tls_cert = None
    args = sys.argv[1:]
    i = 0
    while i < len(args):
        a = args[i]
        if a == "--tls" and i + 2 < len(args):
            tls_key, tls_cert = args[i + 1], args[i + 2]
            i += 3
            continue
        if a == "--min-accepted" and i + 1 < len(args):
            min_accepted = int(args[i + 1])
            i += 2
            continue
        if a.isdigit():
            port = int(a)
        i += 1
    server = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    server.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    server.bind(("127.0.0.1", port))
    server.listen(8)
    mode = "TLS" if tls_key else "plain"
    print("[pool] listening on 127.0.0.1:%d (%s, difficulty %g, min-accepted %d)"
          % (port, mode, DIFFICULTY, min_accepted), flush=True)

    def accept_conn():
        conn, addr = server.accept()
        if tls_key:
            import ssl as ssl_mod
            ctx = ssl_mod.SSLContext(ssl_mod.PROTOCOL_TLS_SERVER)
            ctx.load_cert_chain(certfile=tls_cert, keyfile=tls_key)
            conn = ctx.wrap_socket(conn, server_side=True)
        return conn, addr

    deadline = time.time() + 600
    server.settimeout(1.0)
    while time.time() < deadline:
        try:
            conn, addr = accept_conn()
        except socket.timeout:
            with lock:
                if accepted_count >= min_accepted:
                    break
            continue
        except ssl.SSLError as exc:  # client rejected our certificate
            print("[pool] TLS handshake refused: %s" % exc, flush=True)
            continue
        threading.Thread(target=handle_client, args=(conn, addr),
                         daemon=True).start()
        with lock:
            if accepted_count >= min_accepted:
                break
    server.close()
    with lock:
        print("[pool] done: %d accepted share(s)" % accepted_count, flush=True)
    sys.exit(0 if accepted_count > 0 else 1)


if __name__ == "__main__":
    main()
