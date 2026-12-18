"""Encode synthetic ADS-B Extended Squitter messages and check Mode S CRCs."""

import math


MODE_S_POLYNOMIAL = 0x1FFF409
CPR_SCALE = 1 << 17
CALLSIGN_ALPHABET = "#ABCDEFGHIJKLMNOPQRSTUVWXYZ##### ###############0123456789######"


def mode_s_remainder(frame):
    """Return the CRC remainder of a complete Mode S bit string."""
    remainder = int.from_bytes(frame, "big")
    for bit in range(remainder.bit_length() - 1, 23, -1):
        if remainder & (1 << bit):
            remainder ^= MODE_S_POLYNOMIAL << (bit - 24)
    return remainder


def encode_df17(icao, payload):
    """Return the 28 hex digits of a DF17 message, including its CRC."""
    address = bytes.fromhex(icao)
    if len(address) != 3:
        raise ValueError("ICAO address must be three bytes")

    # The first byte holds downlink format 17 and capability 5.
    data = bytes([0x8D]) + address + payload.to_bytes(7, "big")
    remainder = mode_s_remainder(data + bytes(3))
    return (data + remainder.to_bytes(3, "big")).hex().upper()


def encode_identification(icao, callsign, category=0):
    """Encode a type 4 identification message, including its ADS-B category."""
    if len(callsign) > 8 or "#" in callsign:
        raise ValueError("callsign must have up to eight ADS-B characters")
    if type(category) is not int or not 0 <= category <= 7:
        raise ValueError("category must be an integer from 0 to 7")
    payload = (4 << 3) | category
    for character in callsign.ljust(8):
        payload = (payload << 6) | CALLSIGN_ALPHABET.index(character)
    return encode_df17(icao, payload)


def longitude_zones(latitude):
    absolute_latitude = abs(latitude)
    if absolute_latitude >= 87:
        return 2 if absolute_latitude == 87 else 1
    cosine = math.cos(math.radians(absolute_latitude))
    angle = math.acos(1 - (1 - math.cos(math.pi / 30)) / (cosine * cosine))
    return min(59, math.floor(2 * math.pi / angle))


def encode_position(icao, latitude, longitude, altitude_ft, odd):
    """Encode a type 11 airborne position using even or odd CPR."""
    altitude_steps = round((altitude_ft + 1000) / 25)
    if not 0 <= altitude_steps < 2048:
        raise ValueError("altitude is outside the 25-foot encoding range")

    # Q occupies bit 4. The remaining bits represent 25-foot steps.
    altitude_code = ((altitude_steps & 0x7F0) << 1) | 0x10 | (altitude_steps & 0xF)
    parity = int(odd)
    latitude_zone = 360 / (60 - parity)
    longitude_zone = 360 / max(longitude_zones(latitude) - parity, 1)
    cpr_lat = math.floor(CPR_SCALE * (latitude % latitude_zone) / latitude_zone + 0.5) % CPR_SCALE
    cpr_lon = math.floor(CPR_SCALE * (longitude % longitude_zone) / longitude_zone + 0.5) % CPR_SCALE

    payload = (11 << 51) | (altitude_code << 36) | (parity << 34) | (cpr_lat << 17) | cpr_lon
    return encode_df17(icao, payload)
