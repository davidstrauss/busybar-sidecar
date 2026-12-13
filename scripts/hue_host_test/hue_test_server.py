#!/usr/bin/env python3
"""Fake Hue bridge for the host test of applications/system/hue/hue_client.c.

Generates a throwaway PKI shaped like a Hue bridge's (EC P-256 root named like
Signify's "root-bridge", leaf CN = upper-case bridge id, no subjectAltName),
writes the test root as a C file defining hue_root_ca_pem, then serves HTTPS on
three ports: the real-looking bridge, the same CN under a foreign root, and a
TLS 1.2-only bridge. Requires the 'cryptography' package.

Usage: hue_test_server.py <out_dir> <good_port> <foreign_port> <tls12_port>
"""

import datetime
import http.server
import json
import ssl
import sys
import threading
import time
from pathlib import Path

from cryptography import x509
from cryptography.hazmat.primitives import hashes, serialization
from cryptography.hazmat.primitives.asymmetric import ec
from cryptography.x509.oid import ExtendedKeyUsageOID, NameOID

BRIDGE_ID = "001788FFFE123456"
APP_KEY = "testkey-0123456789abcdefghijklmnopqrstuv"


def name(org: str, cn: str) -> x509.Name:
    return x509.Name(
        [
            x509.NameAttribute(NameOID.COUNTRY_NAME, "NL"),
            x509.NameAttribute(NameOID.ORGANIZATION_NAME, org),
            x509.NameAttribute(NameOID.COMMON_NAME, cn),
        ]
    )


def make_root():
    key = ec.generate_private_key(ec.SECP256R1())
    subject = name("Philips Hue", "root-bridge")
    now = datetime.datetime.now(datetime.timezone.utc)
    cert = (
        x509.CertificateBuilder()
        .subject_name(subject)
        .issuer_name(subject)
        .public_key(key.public_key())
        .serial_number(x509.random_serial_number())
        .not_valid_before(now - datetime.timedelta(days=1))
        .not_valid_after(now + datetime.timedelta(days=3650))
        .add_extension(x509.BasicConstraints(ca=True, path_length=None), critical=True)
        .add_extension(
            x509.KeyUsage(
                digital_signature=True,
                content_commitment=False,
                key_encipherment=False,
                data_encipherment=False,
                key_agreement=False,
                key_cert_sign=True,
                crl_sign=True,
                encipher_only=False,
                decipher_only=False,
            ),
            critical=True,
        )
        .sign(key, hashes.SHA256())
    )
    return key, cert


def make_leaf(root_key, root_cert):
    key = ec.generate_private_key(ec.SECP256R1())
    now = datetime.datetime.now(datetime.timezone.utc)
    cert = (
        x509.CertificateBuilder()
        .subject_name(name("Philips Hue", BRIDGE_ID))
        .issuer_name(root_cert.subject)
        .public_key(key.public_key())
        .serial_number(int(BRIDGE_ID, 16))
        .not_valid_before(now - datetime.timedelta(days=1))
        .not_valid_after(now + datetime.timedelta(days=3650))
        .add_extension(x509.BasicConstraints(ca=False, path_length=None), critical=True)
        .add_extension(x509.ExtendedKeyUsage([ExtendedKeyUsageOID.SERVER_AUTH]), critical=False)
        .sign(root_key, hashes.SHA256())
    )
    return key, cert


def write_pair(out_dir: Path, stem: str, key, cert) -> tuple[Path, Path]:
    cert_path = out_dir / f"{stem}.crt"
    key_path = out_dir / f"{stem}.key"
    cert_path.write_bytes(cert.public_bytes(serialization.Encoding.PEM))
    key_path.write_bytes(
        key.private_bytes(
            serialization.Encoding.PEM,
            serialization.PrivateFormat.PKCS8,
            serialization.NoEncryption(),
        )
    )
    return cert_path, key_path


def write_root_c(out_dir: Path, root_cert) -> None:
    pem = root_cert.public_bytes(serialization.Encoding.PEM).decode()
    lines = "".join(f'    "{line}\\n"\n' for line in pem.strip().splitlines())
    (out_dir / "test_root_ca.c").write_text(
        '#include "hue_root_ca.h"\n\nconst char hue_root_ca_pem[] =\n' + lines + "    ;\n"
    )


class BridgeHandler(http.server.BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def log_message(self, fmt, *args):
        sys.stderr.write("[server] " + (fmt % args) + "\n")

    def send_json(self, status: int, payload) -> None:
        body = json.dumps(payload).encode()
        self.send_response(status)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def read_body(self) -> bytes:
        return self.rfile.read(int(self.headers.get("Content-Length", "0")))

    def has_key(self) -> bool:
        return self.headers.get("hue-application-key") == APP_KEY

    def do_GET(self):
        if self.path == "/api/0/config":
            self.send_json(200, {"name": "Test bridge", "bridgeid": BRIDGE_ID, "swversion": "1"})
        elif self.path == "/big":
            self.send_json(200, {"data": "x" * (100 * 1024)})
        elif self.path == "/eventstream/clip/v2" and self.has_key():
            self.stream_events()
        elif self.path.startswith("/clip/v2/resource/") and self.has_key():
            self.send_json(200, {"errors": [], "data": []})
        else:
            self.send_json(403, {"errors": [{"description": "unauthorized user"}], "data": []})

    def do_POST(self):
        body = json.loads(self.read_body() or b"{}")
        if self.path == "/api" and body.get("devicetype") == "busybar#sidecar":
            self.send_json(200, [{"success": {"username": APP_KEY, "clientkey": "0" * 32}}])
        else:
            self.send_json(400, [{"error": {"type": 2, "description": "bad body"}}])

    def do_PUT(self):
        self.read_body()
        status = 200 if self.has_key() else 403
        self.send_json(status, {"errors": [], "data": [{"rid": "x", "rtype": "light"}]})

    def write_chunk(self, text: str) -> None:
        data = text.encode()
        self.wfile.write(f"{len(data):x}\r\n".encode() + data + b"\r\n")
        self.wfile.flush()

    def stream_events(self) -> None:
        self.send_response(200)
        self.send_header("Content-Type", "text/event-stream")
        self.send_header("Transfer-Encoding", "chunked")
        self.end_headers()
        self.write_chunk(": hi\n\n")
        try:
            for i in range(10):
                time.sleep(1)
                event = [
                    {
                        "type": "update",
                        "data": [
                            {
                                "type": "button",
                                "id": "00000000-0000-4000-8000-00000000000%d" % i,
                                "button": {"button_report": {"event": "short_release"}},
                            }
                        ],
                    }
                ]
                self.write_chunk(f"id: {i}:0\ndata: {json.dumps(event)}\n\n")
        except (BrokenPipeError, ConnectionResetError, ssl.SSLError):
            pass
        self.close_connection = True


def serve(port: int, cert: Path, key: Path, tls12_only: bool) -> None:
    context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    context.load_cert_chain(cert, key)
    if tls12_only:
        context.maximum_version = ssl.TLSVersion.TLSv1_2
    server = http.server.ThreadingHTTPServer(("127.0.0.1", port), BridgeHandler)
    server.socket = context.wrap_socket(server.socket, server_side=True)
    threading.Thread(target=server.serve_forever, daemon=True).start()


def main() -> None:
    out_dir = Path(sys.argv[1])
    good_port, foreign_port, tls12_port = (int(p) for p in sys.argv[2:5])
    out_dir.mkdir(parents=True, exist_ok=True)

    root_key, root_cert = make_root()
    leaf_cert, leaf_key = write_pair(out_dir, "bridge", *make_leaf(root_key, root_cert))
    foreign_root_key, foreign_root_cert = make_root()
    foreign_cert, foreign_key = write_pair(
        out_dir, "foreign", *make_leaf(foreign_root_key, foreign_root_cert)
    )
    write_root_c(out_dir, root_cert)

    serve(good_port, leaf_cert, leaf_key, tls12_only=False)
    serve(foreign_port, foreign_cert, foreign_key, tls12_only=False)
    serve(tls12_port, leaf_cert, leaf_key, tls12_only=True)
    (out_dir / "ready").write_text("ready\n")

    while True:
        time.sleep(3600)


if __name__ == "__main__":
    main()
