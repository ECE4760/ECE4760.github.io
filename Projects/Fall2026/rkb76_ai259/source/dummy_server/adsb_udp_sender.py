"""Send aircraft snapshots from the computer to a Pico W over UDP."""

import argparse
import ipaddress
import json
import math
import socket
import time
from dataclasses import dataclass
from itertools import count
from pathlib import Path

from adsb_raw_frames import encode_identification, encode_position


MAX_PAYLOAD_BYTES = 1200
MAX_SNAPSHOT_AGE_SECONDS = 5
MAX_POSITION_AGE_SECONDS = 15
DEMO_AIRCRAFT = {"hex": "a1b2c3", "lat": 40.72, "lon": -73.98, "alt_ft": 8400}
PLAYBACK_SECONDS = 300
ITHACA_LAT, ITHACA_LON = 42.4439, -76.5031
DETECTION_RADIUS_MI = 100
EARTH_RADIUS_MI = 3958.76


@dataclass(frozen=True)
class Flight:
    number: int
    heading_deg: int
    offset_mi: float
    closest_second: int
    speed_mph: int
    initial_alt_ft: int
    vertical_speed_fpm: int


# The offset is the signed distance to the right of the course at closest
# approach. A closest-approach time can fall before or after the playback.
ITHACA_FLIGHTS = (
    Flight(1, 62, 8, 120, 440, 34000, 0),
    Flight(2, 184, -21, 210, 215, 3600, -450),
    Flight(3, 312, 34, 80, 360, 6000, 1450),
    Flight(4, 101, -67, 290, 505, 38000, -1300),
    Flight(5, 224, 78, 505, 490, 29000, 0),
    Flight(6, 69, -72, -381, 475, 32000, 350),
    Flight(7, 142, 99.6, 175, 500, 24000, -600),
    Flight(8, 16, -65, 781, 390, 15500, -750),
    Flight(9, 275, 82, -259, 445, 27000, 500),
    Flight(10, 346, -48, 250, 155, 1900, 230),
)

# Fictional ADS-B category set A: light, medium 1/2, and heavy aircraft.
# Carried in identification frames so the Pico can exercise spoken categories.
ITHACA_CATEGORIES = {1: 3, 2: 1, 3: 2, 4: 5, 5: 3, 6: 3, 7: 2, 8: 2, 9: 5, 10: 1}


def ithaca_aircraft(second):
    center_lat, center_lon = map(math.radians, (ITHACA_LAT, ITHACA_LON))
    aircraft = []
    for flight in ITHACA_FLIGHTS:
        along_mi = (second - flight.closest_second) * flight.speed_mph / 3600
        distance_mi = math.hypot(along_mi, flight.offset_mi)
        if distance_mi > DETECTION_RADIUS_MI:
            continue

        # Convert the distance and bearing from Ithaca to a point on Earth.
        bearing = math.radians(flight.heading_deg) + math.atan2(flight.offset_mi, along_mi)
        arc = distance_mi / EARTH_RADIUS_MI
        lat = math.asin(
            math.sin(center_lat) * math.cos(arc)
            + math.cos(center_lat) * math.sin(arc) * math.cos(bearing)
        )
        lon = center_lon + math.atan2(
            math.sin(bearing) * math.sin(arc) * math.cos(center_lat),
            math.cos(arc) - math.sin(center_lat) * math.sin(lat),
        )
        aircraft.append({
            "hex": f"f100{flight.number:02d}",
            "flight": f"SIM{flight.number:03d}",
            "lat": round(math.degrees(lat), 5),
            "lon": round(math.degrees(lon), 5),
            "alt_ft": round(flight.initial_alt_ft + second * flight.vertical_speed_fpm / 60),
        })
    return aircraft


def playback_seconds():
    start = time.monotonic()
    for second in range(PLAYBACK_SECONDS):
        deadline = start + second
        delay = deadline - time.monotonic()
        if delay > 0:
            time.sleep(delay)
        # Skip expired snapshots after a delay so the Pico receives current positions.
        if time.monotonic() < deadline + 1:
            yield second

    remaining = start + PLAYBACK_SECONDS - time.monotonic()
    if remaining > 0:
        time.sleep(remaining)


def raw_frame_schedule():
    """Yield replay time in milliseconds and the matching ADS-B frame."""
    previous = set()
    for second in range(PLAYBACK_SECONDS):
        aircraft = ithaca_aircraft(second)
        frames = []
        for index, plane in enumerate(aircraft):
            icao = plane["hex"]
            offset_ms = index * 40
            position = (icao, plane["lat"], plane["lon"], plane["alt_ft"])
            frames.append((offset_ms, encode_position(*position, odd=False)))
            frames.append((offset_ms + 500, encode_position(*position, odd=True)))
            if icao not in previous or second % 5 == 0:
                category = ITHACA_CATEGORIES[int(icao[-2:])]
                frames.append((offset_ms + 20, encode_identification(icao, plane["flight"], category)))

        for offset_ms, frame in sorted(frames):
            yield second * 1000 + offset_ms, frame
        previous = {plane["hex"] for plane in aircraft}


def send_raw_replay(sender, destination):
    print("Playing five minutes of synthetic Ithaca ADS-B frames.", flush=True)
    start = time.monotonic()
    sent = 0
    last_error = None
    for sequence, (rx_ms, frame) in enumerate(raw_frame_schedule(), 1):
        deadline = start + rx_ms / 1000
        delay = deadline - time.monotonic()
        if delay > 0:
            time.sleep(delay)
        if time.monotonic() >= deadline + 0.1:
            continue

        packet = {"seq": sequence, "rx_ms": rx_ms, "frame": frame}
        payload = json.dumps(packet, separators=(",", ":")).encode("ascii")
        try:
            sender.sendto(payload, destination)
        except OSError as error:
            message = str(error)
            if message != last_error:
                print(f"Waiting: {message}", flush=True)
            last_error = message
        else:
            sent += 1
            last_error = None
            if sent == 1 or sent % 100 == 0:
                print(f"Sent {sent} raw frames ({rx_ms / 1000:.1f} s into replay)", flush=True)

    remaining = start + PLAYBACK_SECONDS - time.monotonic()
    if remaining > 0:
        time.sleep(remaining)
    print(f"Raw replay complete. Sent {sent} frames.", flush=True)
    return 0 if sent else 1


def read_aircraft(path):
    with path.open(encoding="utf-8") as source:
        snapshot = json.load(source)

    if not isinstance(snapshot, dict) or not isinstance(snapshot.get("aircraft"), list):
        raise ValueError("expected a decoder snapshot with an aircraft list")

    generated_at = snapshot.get("now")
    if type(generated_at) not in (int, float):
        raise ValueError("expected a decoder timestamp in the 'now' field")

    snapshot_age = time.time() - generated_at
    if not -1 <= snapshot_age <= MAX_SNAPSHOT_AGE_SECONDS:
        raise ValueError("decoder timestamp is stale or ahead of the computer clock")

    positions = []
    for aircraft in snapshot["aircraft"]:
        if not isinstance(aircraft, dict):
            continue

        hex_id = aircraft.get("hex")
        lat, lon = aircraft.get("lat"), aircraft.get("lon")
        age = aircraft.get("seen_pos")
        if not (
            isinstance(hex_id, str) and len(hex_id) in (6, 7)
            and type(lat) in (int, float) and -90 <= lat <= 90
            and type(lon) in (int, float) and -180 <= lon <= 180
            and type(age) in (int, float) and age >= 0
            and age + max(snapshot_age, 0) <= MAX_POSITION_AGE_SECONDS
        ):
            continue

        altitude = aircraft.get("alt_baro", aircraft.get("altitude"))
        record = {
            "hex": hex_id,
            "lat": round(lat, 5),
            "lon": round(lon, 5),
            "alt_ft": altitude if type(altitude) is int else None,
        }
        positions.append((age, record))

    positions.sort(key=lambda position: position[0])
    return [record for _, record in positions]


def pack_snapshot(sequence, aircraft):
    selected = []
    snapshot = {"seq": sequence, "aircraft": selected}
    payload = json.dumps(snapshot, separators=(",", ":")).encode("ascii")
    for record in aircraft:
        selected.append(record)
        candidate = json.dumps(snapshot, separators=(",", ":")).encode("ascii")
        if len(candidate) > MAX_PAYLOAD_BYTES:
            selected.pop()
            break
        payload = candidate
    return payload, len(selected)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--host", default="192.168.4.1", type=ipaddress.IPv4Address)
    parser.add_argument("--port", default=5005, type=int, help="Pico UDP port (default: 5005)")
    mode = parser.add_mutually_exclusive_group(required=True)
    mode.add_argument("--demo", action="store_true", help="send one fictional aircraft every second")
    mode.add_argument("--simulate", action="store_true", help="replay five minutes of fictional Ithaca traffic")
    mode.add_argument("--simulate-raw", action="store_true", help="replay the Ithaca traffic as raw DF17 frames")
    mode.add_argument("--aircraft-json", type=Path, help="path to the live decoder's aircraft.json")
    args = parser.parse_args()
    if not 1 <= args.port <= 65535:
        parser.error("--port must be between 1 and 65535")

    destination = (str(args.host), args.port)
    print(f"Sending to {args.host}:{args.port} (Ctrl+C to stop)", flush=True)
    if args.simulate:
        print("Playing five minutes of fictional traffic within 100 miles of Ithaca, NY.", flush=True)

    seconds = playback_seconds() if args.simulate else count()
    sent_packets = 0
    last_error = None
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as sender:
        if args.simulate_raw:
            return send_raw_replay(sender, destination)
        for second in seconds:
            sequence = second + 1
            try:
                if args.simulate:
                    aircraft = ithaca_aircraft(second)
                elif args.demo:
                    aircraft = [DEMO_AIRCRAFT]
                else:
                    aircraft = read_aircraft(args.aircraft_json)
                payload, sent_count = pack_snapshot(sequence, aircraft)
                sender.sendto(payload, destination)
            except (OSError, ValueError) as error:
                message = str(error)
                if message != last_error:
                    print(f"Waiting: {message}", flush=True)
                last_error = message
            else:
                sent_packets += 1
                print(f"Sent #{sequence}: {sent_count} aircraft, {len(payload)} bytes", flush=True)
                last_error = None
            if not args.simulate:
                time.sleep(1)

    print(f"Playback complete. Sent {sent_packets}/{PLAYBACK_SECONDS} scheduled snapshots.", flush=True)
    return 0 if sent_packets else 1


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except KeyboardInterrupt:
        print("\nStopped.")
