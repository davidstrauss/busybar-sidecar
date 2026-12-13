#!/usr/bin/env python3
"""Fake LAN devices for the host test of lib/lan_http and its users.

Generates a throwaway PKI shaped like a Hue bridge's (EC P-256 root named like
Signify's "root-bridge", leaf CN = upper-case bridge id, no subjectAltName) and
two self-signed RSA certificates shaped like the one every WiiM / LinkPlay unit
shares (CN=www.linkplay.com). Writes the Hue test root to root.pem and the
SHA-256 of the LinkPlay-like certificate to linkplay.sha256, then serves on
consecutive ports from <base_port>:

  +0  Hue bridge                       +4  TOFU: a different self-signed cert
  +1  same CN under a foreign root     +5  TOFU: LinkPlay-like, TLS 1.2 only
  +2  Hue bridge, TLS 1.2 only         +6  plain HTTP (LinkPlay API and UPnP)
  +3  TOFU: LinkPlay-like cert

Any request that reaches port +4 creates <out_dir>/mismatch_hit, so the test
can check that a pin mismatch sends nothing. Requires 'cryptography'.

Usage: hue_test_server.py <out_dir> <base_port>
"""

import datetime
import hashlib
import html
import http.server
import json
import ssl
import sys
import threading
import time
from pathlib import Path

from cryptography import x509
from cryptography.hazmat.primitives import hashes, serialization
from cryptography.hazmat.primitives.asymmetric import ec, rsa
from cryptography.x509.oid import ExtendedKeyUsageOID, NameOID

BRIDGE_ID = "001788FFFE123456"
APP_KEY = "testkey-0123456789abcdefghijklmnopqrstuv"
SOAP_PLAY_QUEUE = '"urn:schemas-wiimu-com:service:PlayQueue:1#GetKeyMapping"'

KEY_LIST = (
    '<?xml version="1.0"?><KeyList><ListName>KeyMappingQueue</ListName>'
    "<MaxNumber>33</MaxNumber><Key0/>"
    "<Key1><Name>Focus &amp; Flow</Name><Url>https://example/1</Url>"
    "<Metadata>&lt;DIDL-Lite&gt;&lt;Name&gt;not a key&lt;/Name&gt;&lt;/DIDL-Lite&gt;</Metadata>"
    "<Source>YouTubeMusic</Source></Key1>"
    "<Key2><Name></Name></Key2>"
    "<Key3><Name>Radio Paradise</Name><Source>TuneIn</Source></Key3>"
    "</KeyList>"
)


def name(org: str, cn: str) -> x509.Name:
    return x509.Name(
        [
            x509.NameAttribute(NameOID.COUNTRY_NAME, "NL"),
            x509.NameAttribute(NameOID.ORGANIZATION_NAME, org),
            x509.NameAttribute(NameOID.COMMON_NAME, cn),
        ]
    )


def validity(builder):
    now = datetime.datetime.now(datetime.timezone.utc)
    return builder.not_valid_before(now - datetime.timedelta(days=1)).not_valid_after(
        now + datetime.timedelta(days=3650)
    )


def make_root():
    key = ec.generate_private_key(ec.SECP256R1())
    subject = name("Philips Hue", "root-bridge")
    builder = (
        x509.CertificateBuilder()
        .subject_name(subject)
        .issuer_name(subject)
        .public_key(key.public_key())
        .serial_number(x509.random_serial_number())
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
    )
    return key, validity(builder).sign(key, hashes.SHA256())


def make_leaf(root_key, root_cert):
    key = ec.generate_private_key(ec.SECP256R1())
    builder = (
        x509.CertificateBuilder()
        .subject_name(name("Philips Hue", BRIDGE_ID))
        .issuer_name(root_cert.subject)
        .public_key(key.public_key())
        .serial_number(int(BRIDGE_ID, 16))
        .add_extension(x509.BasicConstraints(ca=False, path_length=None), critical=True)
        .add_extension(x509.ExtendedKeyUsage([ExtendedKeyUsageOID.SERVER_AUTH]), critical=False)
    )
    return key, validity(builder).sign(root_key, hashes.SHA256())


def make_self_signed(org: str):
    key = rsa.generate_private_key(public_exponent=65537, key_size=2048)
    subject = x509.Name(
        [
            x509.NameAttribute(NameOID.ORGANIZATION_NAME, org),
            x509.NameAttribute(NameOID.COMMON_NAME, "www.linkplay.com"),
        ]
    )
    builder = (
        x509.CertificateBuilder()
        .subject_name(subject)
        .issuer_name(subject)
        .public_key(key.public_key())
        .serial_number(x509.random_serial_number())
    )
    return key, validity(builder).sign(key, hashes.SHA256())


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


class DeviceHandler(http.server.BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"
    out_dir: Path = Path(".")
    is_mismatch_port = False

    def log_message(self, fmt, *args):
        sys.stderr.write("[server] " + (fmt % args) + "\n")

    def send_body(self, status: int, body: bytes, content_type: str) -> None:
        self.send_response(status)
        self.send_header("Content-Type", content_type)
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def send_json(self, status: int, payload) -> None:
        self.send_body(status, json.dumps(payload).encode(), "application/json")

    def read_body(self) -> bytes:
        return self.rfile.read(int(self.headers.get("Content-Length", "0")))

    def has_key(self) -> bool:
        return self.headers.get("hue-application-key") == APP_KEY

    def note_hit(self) -> bool:
        if self.is_mismatch_port:
            (self.out_dir / "mismatch_hit").write_text(self.path)
        return self.is_mismatch_port

    def do_GET(self):
        if self.note_hit():
            self.send_body(200, b"OK", "text/plain")
        elif self.path == "/httpapi.asp?command=getStatusEx":
            self.send_json(200, {"DeviceName": "Test WiiM", "security": "https/2.0", "preset_key": "12"})
        elif self.path == "/httpapi.asp?command=MCUKeyShortClick:3":
            self.send_body(200, b"OK", "text/plain")
        elif self.path == "/api/0/config":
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
        raw = self.read_body()
        if self.note_hit():
            self.send_body(200, b"OK", "text/plain")
        elif self.path == "/upnp/control/PlayQueue1":
            self.answer_soap(raw)
        else:
            body = json.loads(raw or b"{}")
            if self.path == "/api" and body.get("devicetype") == "busybar#sidecar":
                self.send_json(200, [{"success": {"username": APP_KEY, "clientkey": "0" * 32}}])
            else:
                self.send_json(400, [{"error": {"type": 2, "description": "bad body"}}])

    def do_PUT(self):
        self.read_body()
        status = 200 if self.has_key() else 403
        self.send_json(status, {"errors": [], "data": [{"rid": "x", "rtype": "light"}]})

    def answer_soap(self, raw: bytes) -> None:
        is_valid = (
            self.headers.get("SOAPACTION") == SOAP_PLAY_QUEUE
            and self.headers.get("Content-Type", "").startswith("text/xml")
            and b"<u:GetKeyMapping" in raw
        )
        if not is_valid:
            self.send_body(500, b"bad soap", "text/plain")
            return
        envelope = (
            '<?xml version="1.0"?><s:Envelope xmlns:s="http://schemas.xmlsoap.org/soap/envelope/">'
            '<s:Body><u:GetKeyMappingResponse xmlns:u="urn:schemas-wiimu-com:service:PlayQueue:1">'
            f"<QueueContext>{html.escape(KEY_LIST, quote=False)}</QueueContext>"
            "</u:GetKeyMappingResponse></s:Body></s:Envelope>"
        )
        self.send_body(200, envelope.encode(), 'text/xml; charset="utf-8"')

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


def serve(port: int, out_dir: Path, cert=None, key=None, tls12_only=False, is_mismatch=False):
    handler = type(
        "Handler", (DeviceHandler,), {"out_dir": out_dir, "is_mismatch_port": is_mismatch}
    )
    server = http.server.ThreadingHTTPServer(("127.0.0.1", port), handler)
    if cert is not None:
        context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
        context.load_cert_chain(cert, key)
        if tls12_only:
            context.maximum_version = ssl.TLSVersion.TLSv1_2
        server.socket = context.wrap_socket(server.socket, server_side=True)
    threading.Thread(target=server.serve_forever, daemon=True).start()


def main() -> None:
    out_dir = Path(sys.argv[1])
    base_port = int(sys.argv[2])
    out_dir.mkdir(parents=True, exist_ok=True)

    root_key, root_cert = make_root()
    leaf = write_pair(out_dir, "bridge", *make_leaf(root_key, root_cert))
    foreign_root_key, foreign_root_cert = make_root()
    foreign = write_pair(out_dir, "foreign", *make_leaf(foreign_root_key, foreign_root_cert))
    linkplay_key, linkplay_cert = make_self_signed("linkplay")
    linkplay = write_pair(out_dir, "linkplay", linkplay_key, linkplay_cert)
    other = write_pair(out_dir, "other", *make_self_signed("impostor"))

    (out_dir / "root.pem").write_bytes(root_cert.public_bytes(serialization.Encoding.PEM))
    der = linkplay_cert.public_bytes(serialization.Encoding.DER)
    (out_dir / "linkplay.sha256").write_text(hashlib.sha256(der).hexdigest())

    serve(base_port + 0, out_dir, *leaf)
    serve(base_port + 1, out_dir, *foreign)
    serve(base_port + 2, out_dir, *leaf, tls12_only=True)
    serve(base_port + 3, out_dir, *linkplay)
    serve(base_port + 4, out_dir, *other, is_mismatch=True)
    serve(base_port + 5, out_dir, *linkplay, tls12_only=True)
    serve(base_port + 6, out_dir)
    (out_dir / "ready").write_text("ready\n")

    while True:
        time.sleep(3600)


if __name__ == "__main__":
    main()
