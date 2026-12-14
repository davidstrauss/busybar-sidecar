#!/usr/bin/env python3
"""Read-only dump of a Lutron LEAP processor (HomeWorks QSX, RadioRA 3, Caseta).

Uses the client certificate from a previous pairing (for example
`lap-pair <host>` from pylutron-caseta) and only sends ReadRequests: the
server, the area tree, each area's zones, each zone's definition and status,
each area's scenes and keypad buttons, the virtual buttons, and what each
button does (its programming, presets and their assignments). Nothing is
changed on the processor.

Usage:
    leap_dump.py <host> <cert_dir> <output.json>

<cert_dir> holds the pairing files: the client key (*.key), the client
certificate (*.crt) and the processor's CA certificate (*-bridge.crt).
"""

import json
import socket
import ssl
import sys
from pathlib import Path

LEAP_PORT = 8081
TIMEOUT_S = 10


def find_cert_files(cert_dir):
    directory = Path(cert_dir)
    ca = next(directory.glob("*-bridge.crt"), None)
    key = next(directory.glob("*.key"), None)
    cert = next(
        (path for path in directory.glob("*.crt") if not path.name.endswith("-bridge.crt")),
        None,
    )
    if not (ca and key and cert):
        sys.exit(f"Expected *.key, *.crt and *-bridge.crt in {directory}")
    return ca, cert, key


class Leap:
    def __init__(self, host, ca, cert, key):
        context = ssl.SSLContext(ssl.PROTOCOL_TLS_CLIENT)
        context.load_verify_locations(cafile=str(ca))
        context.load_cert_chain(certfile=str(cert), keyfile=str(key))
        # The processor's certificate names its serial number, not its address.
        context.check_hostname = False
        raw = socket.create_connection((host, LEAP_PORT), timeout=TIMEOUT_S)
        self.sock = context.wrap_socket(raw)
        self.buffer = b""
        self.tag = 0

    def _read_message(self):
        while b"\n" not in self.buffer:
            chunk = self.sock.recv(4096)
            if not chunk:
                raise ConnectionError("Connection closed by the processor")
            self.buffer += chunk
        line, self.buffer = self.buffer.split(b"\n", 1)
        return json.loads(line.decode("utf-8")) if line.strip() else None

    def read(self, url):
        self.tag += 1
        tag = f"dump-{self.tag}"
        request = {
            "CommuniqueType": "ReadRequest",
            "Header": {"Url": url, "ClientTag": tag},
        }
        self.sock.sendall(json.dumps(request).encode("utf-8") + b"\r\n")
        while True:
            message = self._read_message()
            if message and message.get("Header", {}).get("ClientTag") == tag:
                return message


def href_id(href):
    return href.rstrip("/").rsplit("/", 1)[-1]


def hrefs_in(item):
    """Every href in a JSON value, depth first."""
    if isinstance(item, dict):
        if isinstance(item.get("href"), str):
            yield item["href"]
        for value in item.values():
            yield from hrefs_in(value)
    elif isinstance(item, list):
        for value in item:
            yield from hrefs_in(value)


# What a button's programming refers to that is worth reading: its presets and
# what each preset sets. Everything else (zones, areas, devices) is already
# in the dump or would crawl the whole system.
PROGRAMMING_KINDS = ("programmingmodel", "preset", "assignment")

# Lists a preset may have; a processor without one answers with an error.
PRESET_LISTS = (
    "presetassignment",
    "dimmedlevelassignment",
    "shadelevelassignment",
    "spectrumtuninglevelassignment",
    "whitetuninglevelassignment",
)

PROGRAMMING_READS_MAX = 3000


def read_programming(leap, buttons):
    """What each button does: its programming model, presets and assignments."""
    seen = {}
    pending = [
        b["ProgrammingModel"]["href"]
        for b in buttons
        if (b.get("ProgrammingModel") or {}).get("href")
    ]
    while pending and len(seen) < PROGRAMMING_READS_MAX:
        url = pending.pop(0)
        if url in seen:
            continue
        response = leap.read(url)
        seen[url] = response
        parts = url.strip("/").split("/")
        if len(parts) == 2 and parts[0] == "preset":
            pending.extend(f"{url}/{name}" for name in PRESET_LISTS)
        for href in hrefs_in(response.get("Body")):
            kind = href.strip("/").split("/")[0]
            if href not in seen and any(k in kind for k in PROGRAMMING_KINDS):
                pending.append(href)
    return seen


def main():
    if len(sys.argv) != 4:
        sys.exit(__doc__)
    host, cert_dir, output = sys.argv[1:]
    leap = Leap(host, *find_cert_files(cert_dir))

    dump = {
        "server": leap.read("/server"),
        "areas": leap.read("/area"),
        "zones": {},
        "scenes": {},
        "keypads": {},
        "virtualbuttons": leap.read("/virtualbutton"),
    }

    areas = dump["areas"].get("Body", {}).get("Areas", [])
    for area in areas:
        area_id = href_id(area["href"])
        zones = leap.read(f"/area/{area_id}/associatedzone")
        dump["zones"][area_id] = zones
        for zone in zones.get("Body", {}).get("Zones", []):
            zone_id = href_id(zone["href"])
            zone["_definition"] = leap.read(f"/zone/{zone_id}")
            zone["_status"] = leap.read(f"/zone/{zone_id}/status")

        # What changes several zones at once: area scenes, and keypad buttons.
        # A processor without one of these answers with an error status.
        dump["scenes"][area_id] = leap.read(f"/area/{area_id}/associatedareascene")
        stations = leap.read(f"/area/{area_id}/associatedcontrolstation")
        dump["keypads"][area_id] = stations
        for station in (stations.get("Body") or {}).get("ControlStations", []):
            for ganged in station.get("AssociatedGangedDevices") or []:
                device = (ganged.get("Device") or {}).get("href")
                if device:
                    ganged["_buttons"] = leap.read(f"{device}/buttongroup/expanded")

    buttons = [
        button
        for stations in dump["keypads"].values()
        for station in (stations.get("Body") or {}).get("ControlStations", [])
        for ganged in station.get("AssociatedGangedDevices") or []
        for group in ((ganged.get("_buttons") or {}).get("Body") or {}).get(
            "ButtonGroupsExpanded", []
        )
        for button in group.get("Buttons", [])
    ]
    dump["programming"] = read_programming(leap, buttons)

    Path(output).write_text(json.dumps(dump, indent=2) + "\n", encoding="utf-8")

    zone_count = sum(
        len(z.get("Body", {}).get("Zones", [])) for z in dump["zones"].values()
    )
    print(
        f"{len(areas)} areas, {zone_count} zones, {len(buttons)} buttons "
        f"({len(dump['programming'])} programming reads) written to {output}"
    )


if __name__ == "__main__":
    main()
