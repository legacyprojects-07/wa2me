#!/usr/bin/env python3
"""Exercise Qt's actual TLS/WebSocket transport against a local TLS server.

Requires Python 3, openssl and a Qt 4 SSL backend. Test certificates and keys
are ephemeral. This checks the local host stack, not WhatsApp or Symbian TLS.
"""
import base64
import hashlib
import os
import socket
import ssl
import subprocess
import sys
import tempfile
import threading

GUID = b"258EAFA5-E914-47DA-95CA-C5AB0DC85B11"


def receive_exact(conn, size):
    result = b""
    while len(result) < size:
        part = conn.recv(size - len(result))
        if not part:
            raise AssertionError("unexpected socket EOF")
        result += part
    return result


def read_frame(conn):
    first, second = receive_exact(conn, 2)
    if not second & 0x80:
        raise AssertionError("client frame is not masked")
    length = second & 127
    if length == 126:
        length = int.from_bytes(receive_exact(conn, 2), "big")
    elif length == 127:
        length = int.from_bytes(receive_exact(conn, 8), "big")
    if length > 65536:
        raise AssertionError("unexpected large client frame")
    mask = receive_exact(conn, 4)
    payload = receive_exact(conn, length)
    return first & 15, bytes(x ^ mask[i % 4] for i, x in enumerate(payload))


def run_case(executable, cert, key, trusted):
    listener = socket.socket()
    listener.bind(("127.0.0.1", 0))
    listener.listen(1)
    listener.settimeout(12)
    port = listener.getsockname()[1]
    failures = []

    def serve():
        try:
            context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
            context.minimum_version = ssl.TLSVersion.TLSv1
            context.set_ciphers("DEFAULT:@SECLEVEL=0")
            context.load_cert_chain(cert, key)
            raw, _ = listener.accept()
            raw.settimeout(10)
            with raw:
                try:
                    conn = context.wrap_socket(raw, server_side=True)
                    conn.settimeout(10)
                    with conn:
                        request = b""
                        while b"\r\n\r\n" not in request and len(request) < 32768:
                            chunk = conn.recv(4096)
                            if not chunk:
                                raise ConnectionError("peer closed before HTTP upgrade")
                            request += chunk
                        lines = request.split(b"\r\n")
                        if lines[0] != b"GET /socket?test=1 HTTP/1.1":
                            raise AssertionError("incorrect request target: " + repr(lines[0]))
                        headers = dict(line.split(b":", 1) for line in lines[1:] if b":" in line)
                        headers = {k.lower(): v.strip() for k, v in headers.items()}
                        if headers.get(b"host") != ("127.0.0.1:%d" % port).encode():
                            raise AssertionError("incorrect host header")
                        if headers.get(b"origin") != b"https://web.whatsapp.com":
                            raise AssertionError("incorrect origin")
                        accept = base64.b64encode(hashlib.sha1(headers[b"sec-websocket-key"] + GUID).digest())
                        conn.sendall(b"HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\n"
                                     b"Connection: Upgrade\r\nSec-WebSocket-Accept: " + accept + b"\r\n\r\n")
                        conn.sendall(b"\x02\x06hello " + b"\x89\x01?" + b"\x80\x05world")
                        seen = [read_frame(conn), read_frame(conn)]
                        if (2, b"client payload") not in seen or (10, b"?") not in seen:
                            raise AssertionError("incorrect client binary/pong frames: " + repr(seen))
                        conn.sendall(b"\x88\x00")
                        if read_frame(conn) != (8, b""):
                            raise AssertionError("incorrect close response")
                except (ssl.SSLError, ConnectionError, BrokenPipeError) as exc:
                    if trusted:
                        raise exc
        except Exception as exc:
            failures.append(repr(exc))
        finally:
            listener.close()

    thread = threading.Thread(target=serve, daemon=True)
    thread.start()
    env = os.environ.copy()
    env.pop("OPENKNOT_INSECURE_TLS", None)
    proc = subprocess.run([executable, "--network-test", str(port), cert,
                           "trusted" if trusted else "untrusted"], env=env, timeout=15)
    thread.join(15)
    if thread.is_alive() or proc.returncode or failures:
        raise RuntimeError("TLS %s: process=%d errors=%r" % ("trusted" if trusted else "untrusted", proc.returncode, failures))


def run_upload_case(executable, cert, key, pairing=False):
    listener = socket.socket()
    listener.bind(("127.0.0.1", 0))
    listener.listen(1)
    listener.settimeout(12)
    port = listener.getsockname()[1]
    failures = []

    def serve():
        try:
            context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
            context.minimum_version = ssl.TLSVersion.TLSv1
            context.set_ciphers("DEFAULT:@SECLEVEL=0")
            context.load_cert_chain(cert, key)
            raw, _ = listener.accept()
            raw.settimeout(10)
            with context.wrap_socket(raw, server_side=True) as conn:
                request = b""
                while b"\r\n\r\n" not in request and len(request) < 32768:
                    chunk = conn.recv(4096)
                    if not chunk:
                        raise ConnectionError("peer closed before upload upgrade")
                    request += chunk
                headers = dict(line.split(b":", 1) for line in request.split(b"\r\n")[1:] if b":" in line)
                headers = {k.lower(): v.strip() for k, v in headers.items()}
                accept = base64.b64encode(hashlib.sha1(headers[b"sec-websocket-key"] + GUID).digest())
                conn.sendall(b"HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\n"
                             b"Connection: Upgrade\r\nSec-WebSocket-Accept: " + accept + b"\r\n\r\n")
                for index in range(2 if pairing else 1):
                    opcode, payload = read_frame(conn)
                    if opcode != 2 or (index == 0 and not payload.startswith(b"WA\x06\x03")):
                        raise AssertionError("missing encrypted outgoing frame")
                    # Echo the ciphertext for the Qt test to decrypt and inspect.
                    if len(payload) < 126:
                        header = b"\x82" + bytes([len(payload)])
                    else:
                        header = b"\x82\x7e" + len(payload).to_bytes(2, "big")
                    conn.sendall(header + payload)
                if read_frame(conn) != (8, b""):
                    raise AssertionError("missing close after upload acknowledgement")
        except Exception as exc:
            failures.append(repr(exc))
        finally:
            listener.close()

    thread = threading.Thread(target=serve, daemon=True)
    thread.start()
    env = os.environ.copy()
    env.pop("OPENKNOT_INSECURE_TLS", None)
    proc = subprocess.run([executable, "--pair-test" if pairing else "--upload-test", str(port), cert], env=env, timeout=15)
    thread.join(15)
    if thread.is_alive() or proc.returncode or failures:
        raise RuntimeError("pre-key loopback: process=%d errors=%r" % (proc.returncode, failures))
    print("Qt %s loopback: PASS (synthetic Noise keys and server callbacks)" %
          ("pairing replies" if pairing else "pre-key upload"))


def main():
    executable = os.path.abspath(sys.argv[1])
    with tempfile.TemporaryDirectory(prefix="wa-ws-test-") as tmp:
        cert, key, conf = [os.path.join(tmp, name) for name in ("cert.pem", "key.pem", "openssl.cnf")]
        with open(conf, "w", encoding="ascii") as f:
            f.write("[req]\ndistinguished_name=dn\nx509_extensions=ext\nprompt=no\n"
                    "[dn]\nCN=127.0.0.1\n[ext]\nsubjectAltName=IP:127.0.0.1\n"
                    "basicConstraints=critical,CA:TRUE\nkeyUsage=critical,digitalSignature,keyEncipherment,keyCertSign\n")
        subprocess.run(["openssl", "req", "-x509", "-newkey", "rsa:2048", "-nodes", "-days", "1",
                        "-keyout", key, "-out", cert, "-config", conf],
                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, check=True)
        run_case(executable, cert, key, True)
        run_case(executable, cert, key, False)
        if "--include-upload" in sys.argv[2:]:
            run_upload_case(executable, cert, key)
            run_upload_case(executable, cert, key, pairing=True)
    print("Qt WebSocket local TLS: PASS (not WhatsApp or device TLS)")


if __name__ == "__main__":
    main()
