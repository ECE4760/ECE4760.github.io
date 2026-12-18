"""Track aircraft from raw DF17 packets received by the local viewer."""

import math
from dataclasses import dataclass, field
from typing import Optional

from adsb_raw_frames import CALLSIGN_ALPHABET, CPR_SCALE, longitude_zones, mode_s_remainder


CPR_PAIR_WINDOW_MS = 10_000
TRACK_RETENTION_SECONDS = 120
DISPLAY_POSITION_SECONDS = 3


@dataclass(frozen=True)
class CprReport:
    lat: float
    lon: float
    altitude_ft: Optional[int]
    time_ms: int
    received_at: float


@dataclass
class Aircraft:
    last_seen: float
    callsign: str = ""
    callsign_time_ms: int = -1
    reports: dict = field(default_factory=dict)
    position: Optional[tuple] = None
    position_report: Optional[CprReport] = None


def airborne_position(even, odd):
    # Global airborne CPR reconstructs the position from both latitude grids.
    latitude_index = math.floor(59 * even.lat - 60 * odd.lat + 0.5)
    even_lat = 6 * (latitude_index % 60 + even.lat)
    odd_lat = (360 / 59) * (latitude_index % 59 + odd.lat)
    if even_lat >= 270:
        even_lat -= 360
    if odd_lat >= 270:
        odd_lat -= 360
    if abs(even_lat) > 90 or abs(odd_lat) > 90:
        return None

    zones = longitude_zones(even_lat)
    if zones != longitude_zones(odd_lat):
        return None

    use_odd = odd.time_ms > even.time_ms
    latitude, longitude_fraction = (odd_lat, odd.lon) if use_odd else (even_lat, even.lon)
    longitude_index = math.floor(even.lon * (zones - 1) - odd.lon * zones + 0.5)
    longitude_count = max(1, zones - int(use_odd))
    longitude = (360 / longitude_count) * (longitude_index % longitude_count + longitude_fraction)
    return latitude, (longitude + 180) % 360 - 180


class RawAircraftTracker:
    def __init__(self, position_ttl=DISPLAY_POSITION_SECONDS):
        self.position_ttl = position_ttl
        self.source = None
        self.tracks = {}
        self.next_prune_at = 0.0

    def clear(self):
        self.source = None
        self.tracks.clear()
        self.next_prune_at = 0.0

    def prune(self, now):
        if now < self.next_prune_at:
            return
        self.next_prune_at = now + 1
        for address, track in list(self.tracks.items()):
            if now - track.last_seen > TRACK_RETENTION_SECONDS:
                del self.tracks[address]

    def observe(self, packet, peer, received_at):
        frame_hex, time_ms = packet.get("frame"), packet.get("rx_ms")
        if not isinstance(frame_hex, str) or len(frame_hex) != 28 or type(time_ms) is not int or time_ms < 0:
            return
        try:
            frame = bytes.fromhex(frame_hex)
        except ValueError:
            return
        if len(frame) != 14 or frame[0] >> 3 != 17 or mode_s_remainder(frame):
            return

        payload = int.from_bytes(frame[4:11], "big")
        type_code = payload >> 51
        if not (1 <= type_code <= 4 or 9 <= type_code <= 18):
            return

        # Each sender process has its own port and monotonic receive clock.
        if peer != self.source:
            self.clear()
            self.source = peer
        self.prune(received_at)

        address = frame[1:4].hex()
        track = self.tracks.get(address)
        if track is None or received_at - track.last_seen > TRACK_RETENTION_SECONDS:
            track = Aircraft(received_at)
            self.tracks[address] = track
        track.last_seen = received_at

        if type_code <= 4:
            if time_ms >= track.callsign_time_ms:
                characters = (CALLSIGN_ALPHABET[(payload >> shift) & 63] for shift in range(42, -1, -6))
                track.callsign = "".join(characters).replace("#", " ").strip()
                track.callsign_time_ms = time_ms
        else:
            self.update_position(track, payload, time_ms, received_at)

    def update_position(self, track, payload, time_ms, received_at):
        parity = (payload >> 34) & 1
        previous = track.reports.get(parity)
        if previous is not None and time_ms <= previous.time_ms:
            return

        altitude_code = (payload >> 36) & 0xFFF
        altitude_ft = None
        if altitude_code & 0x10:
            steps = ((altitude_code & 0xFE0) >> 1) | (altitude_code & 0xF)
            altitude_ft = steps * 25 - 1000

        track.reports[parity] = CprReport(
            lat=((payload >> 17) & (CPR_SCALE - 1)) / CPR_SCALE,
            lon=(payload & (CPR_SCALE - 1)) / CPR_SCALE,
            altitude_ft=altitude_ft,
            time_ms=time_ms,
            received_at=received_at,
        )
        even, odd = track.reports.get(0), track.reports.get(1)
        if even is None or odd is None or abs(even.time_ms - odd.time_ms) > CPR_PAIR_WINDOW_MS:
            return
        if abs(even.received_at - odd.received_at) > CPR_PAIR_WINDOW_MS / 1000:
            return

        newest = max(even, odd, key=lambda report: report.time_ms)
        if track.position_report is not None and newest.time_ms <= track.position_report.time_ms:
            return
        position = airborne_position(even, odd)
        if position is not None:
            track.position = position
            track.position_report = newest

    def aircraft(self, now):
        if self.source is None:
            return None
        self.prune(now)
        visible = []
        for address, track in sorted(self.tracks.items()):
            report = track.position_report
            if report is None or now - report.received_at >= self.position_ttl:
                continue
            latitude, longitude = track.position
            visible.append({
                "hex": address,
                "flight": track.callsign,
                "lat": latitude,
                "lon": longitude,
                "alt_ft": report.altitude_ft,
            })
        return visible
