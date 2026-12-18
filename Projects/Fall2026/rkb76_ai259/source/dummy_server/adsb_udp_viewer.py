"""Receive ADS-B UDP packets and display aircraft in a local browser."""

import argparse
import ipaddress
import json
import math
import socket
import threading
import time
from contextlib import ExitStack
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path

from adsb_raw_tracker import DISPLAY_POSITION_SECONDS, RawAircraftTracker
from adsb_udp_sender import DETECTION_RADIUS_MI, EARTH_RADIUS_MI, ITHACA_LAT, ITHACA_LON


LOCALHOST = "127.0.0.1"


class PacketMonitor:
    def __init__(self, udp_port, forward_to, latitude=ITHACA_LAT, longitude=ITHACA_LON,
                 radius_mi=DETECTION_RADIUS_MI, position_ttl=DISPLAY_POSITION_SECONDS):
        self.lock = threading.Lock()
        self.listener = f"{LOCALHOST}:{udp_port}"
        self.forward_to = f"{forward_to[0]}:{forward_to[1]}" if forward_to else None
        self.received_count = 0
        self.forwarded_count = 0
        self.forward_error = None
        self.latest = None
        self.received_at = None
        self.raw_tracker = RawAircraftTracker(position_ttl=position_ttl)
        self.latitude = latitude
        self.longitude = longitude
        self.radius_mi = radius_mi

    def record(self, payload, peer, received_at, forward_error):
        packet = {
            "source": f"{peer[0]}:{peer[1]}",
            "bytes": len(payload),
            "text": payload.decode("utf-8", errors="replace"),
        }
        try:
            data = json.loads(packet["text"])
        except (ValueError, RecursionError):
            data = None

        with self.lock:
            if isinstance(data, dict):
                if isinstance(data.get("aircraft"), list):
                    self.raw_tracker.clear()
                else:
                    self.raw_tracker.observe(data, peer, received_at)
            self.received_count += 1
            self.latest = packet
            self.received_at = received_at
            self.forward_error = forward_error
            if self.forward_to and forward_error is None:
                self.forwarded_count += 1

    def snapshot(self):
        with self.lock:
            now = time.monotonic()
            age = None if self.received_at is None else now - self.received_at
            return {
                "listener": self.listener,
                "received_count": self.received_count,
                "latest": self.latest,
                "received_at": self.received_at,
                "age_seconds": age,
                "raw_aircraft": self.raw_tracker.aircraft(now),
                "forward_to": self.forward_to,
                "forwarded_count": self.forwarded_count,
                "forward_error": self.forward_error,
                "radar": {
                    "lat": self.latitude,
                    "lon": self.longitude,
                    "radius_mi": self.radius_mi,
                    "earth_radius_mi": EARTH_RADIUS_MI,
                    "title": "Ithaca radar" if (self.latitude, self.longitude) == (ITHACA_LAT, ITHACA_LON) else "Local radar",
                },
            }


def receive_packets(listener, relay, forward_to, monitor, stopping):
    while not stopping.is_set():
        try:
            payload, peer = listener.recvfrom(65535)
        except socket.timeout:
            continue

        received_at = time.monotonic()
        forward_error = None
        if relay is not None:
            try:
                relay.sendto(payload, forward_to)
            except OSError as error:
                forward_error = str(error)
        monitor.record(payload, peer, received_at, forward_error)


def viewer_handler(monitor, html):
    class ViewerHandler(BaseHTTPRequestHandler):
        def do_GET(self):
            path = self.path.partition("?")[0]
            if path == "/":
                content_type = "text/html; charset=utf-8"
                body = html
            elif path == "/api/state":
                content_type = "application/json"
                body = json.dumps(monitor.snapshot()).encode("utf-8")
            else:
                self.send_error(404)
                return

            self.send_response(200)
            self.send_header("Content-Type", content_type)
            self.send_header("Content-Length", str(len(body)))
            self.send_header("Cache-Control", "no-store")
            self.end_headers()
            try:
                self.wfile.write(body)
            except (BrokenPipeError, ConnectionResetError):
                pass

        def log_message(self, _format, *args):
            pass

    return ViewerHandler


def port_number(value):
    try:
        port = int(value)
    except ValueError as error:
        raise argparse.ArgumentTypeError("port must be an integer") from error
    if not 1 <= port <= 65535:
        raise argparse.ArgumentTypeError("port must be between 1 and 65535")
    return port


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--udp-port", type=port_number, default=5005, help="local UDP port (default: 5005)")
    parser.add_argument("--web-port", type=port_number, default=8080, help="local HTTP port (default: 8080)")
    parser.add_argument("--forward-host", type=ipaddress.IPv4Address, help="also forward datagrams to this Pico IP")
    parser.add_argument("--forward-port", type=port_number, default=5005, help="Pico UDP port (default: 5005)")
    parser.add_argument("--lat", type=float, default=ITHACA_LAT, help="radar center latitude")
    parser.add_argument("--lon", type=float, default=ITHACA_LON, help="radar center longitude")
    parser.add_argument("--range-mi", type=float, default=DETECTION_RADIUS_MI)
    parser.add_argument("--position-ttl", type=float, default=DISPLAY_POSITION_SECONDS,
                        help="seconds to retain the last decoded position")
    args = parser.parse_args()
    if not -90 <= args.lat <= 90 or not -180 <= args.lon <= 180:
        parser.error("latitude or longitude is outside its valid range")
    if not all(math.isfinite(value) and value > 0 for value in (args.range_mi, args.position_ttl)):
        parser.error("range and position lifetime must be finite positive values")

    forward_to = None
    if args.forward_host is not None:
        if args.forward_host.is_unspecified or (
            args.forward_host.is_loopback and args.forward_port == args.udp_port
        ):
            parser.error("the forwarding destination must differ from the local UDP listener")
        forward_to = (str(args.forward_host), args.forward_port)

    try:
        html = Path(__file__).with_name("adsb_udp_viewer.html").read_bytes()
        monitor = PacketMonitor(args.udp_port, forward_to, args.lat, args.lon,
                                args.range_mi, args.position_ttl)
        with ExitStack() as resources:
            listener = resources.enter_context(socket.socket(socket.AF_INET, socket.SOCK_DGRAM))
            listener.bind((LOCALHOST, args.udp_port))
            listener.settimeout(0.25)

            relay = None
            if forward_to is not None:
                relay = resources.enter_context(socket.socket(socket.AF_INET, socket.SOCK_DGRAM))
                relay.setblocking(False)

            handler = viewer_handler(monitor, html)
            server = resources.enter_context(ThreadingHTTPServer((LOCALHOST, args.web_port), handler))
            stopping = threading.Event()
            receiver = threading.Thread(
                target=receive_packets, args=(listener, relay, forward_to, monitor, stopping)
            )
            receiver.start()
            try:
                print(f"Open http://{LOCALHOST}:{args.web_port} in your browser.", flush=True)
                print(f"Listening for UDP on {monitor.listener} (Ctrl+C to stop)", flush=True)
                if monitor.forward_to:
                    print(f"Forwarding each datagram to {monitor.forward_to}", flush=True)
                server.serve_forever()
            finally:
                stopping.set()
                receiver.join()
    except OSError as error:
        parser.exit(1, f"Viewer error: {error}\n")


if __name__ == "__main__":
    try:
        main()
    except KeyboardInterrupt:
        print("\nStopped.")
