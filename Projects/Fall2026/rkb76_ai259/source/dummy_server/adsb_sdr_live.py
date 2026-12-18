"""Receive live 1090 MHz ADS-B from an RTL-SDR and feed the local radar viewer."""

import argparse
from contextlib import ExitStack
import ipaddress
import json
import math
from pathlib import Path
import shutil
import socket
import subprocess
import sys
import time

from adsb_raw_frames import mode_s_remainder
from adsb_udp_sender import DETECTION_RADIUS_MI, ITHACA_LAT, ITHACA_LON
from adsb_udp_viewer import port_number


def avr_frame(line):
    """Accept a complete AVR line and return a CRC-valid, 112-bit DF17 frame."""
    line = line.strip()
    # Read the hexadecimal payload after the AVR prefix and skip the optional receiver timestamp
    if line.startswith(b"*"):
        frame = line[1:-1]
    elif line.startswith(b"@"):
        frame = line[13:-1]
    else:
        return None
    if not line.endswith(b";") or len(frame) != 28:
        return None
    try:
        decoded = bytes.fromhex(frame.decode("ascii"))
    except (ValueError, UnicodeError):
        return None
    # Accept only DF17 frames with a zero Mode S checksum remainder
    if len(decoded) != 14 or decoded[0] >> 3 != 17 or mode_s_remainder(decoded):
        return None
    return frame.decode("ascii").upper()


# Give each child process time to shut down before forcing it to exit
def terminate(process):
    if process.poll() is None:
        process.terminate()
        try:
            process.wait(timeout=5)
        except subprocess.TimeoutExpired:
            process.kill()
            process.wait()


# Report a decoder or viewer failure instead of waiting silently for more data
def check_processes(processes):
    for label, process in processes:
        result = process.poll()
        if result is not None:
            raise RuntimeError(f"{label} exited with code {result}. See its terminal output above.")


# Allow readsb to open its loopback TCP listener while checking that its process is still running
def connect_decoder(port, processes):
    deadline = time.monotonic() + 15
    while True:
        check_processes(processes)
        try:
            connection = socket.create_connection(("127.0.0.1", port), timeout=1)
            connection.settimeout(1)
            return connection
        except OSError:
            if time.monotonic() >= deadline:
                raise RuntimeError(f"The decoder did not open TCP port {port} within 15 seconds.")
            time.sleep(0.2)


# Read the decoder stream and forward each complete record to the viewer over local UDP
def forward_frames(connection, sender, destination, processes):
    start = time.monotonic()
    last_status = start
    received = 0
    pending = b""
    while True:
        check_processes(processes)
        try:
            block = connection.recv(65536)
        except socket.timeout:
            block = None
        if block == b"":
            raise RuntimeError("The SDR decoder disconnected.")
        if block:
            # TCP can split a record between reads or return several records together
            pending += block
            lines = pending.split(b"\n")
            pending = lines.pop()
            # Discard an oversized partial record so a missing newline cannot keep growing the buffer
            if len(pending) > 4096:
                pending = b""
            for line in lines:
                frame = avr_frame(line)
                if frame is None:
                    continue
                received += 1
                # Use elapsed host time so changes to the system clock cannot break position pairing
                packet = {
                    "seq": received,
                    "rx_ms": round((time.monotonic() - start) * 1000),
                    "frame": frame,
                    "source": "sdr",
                }
                sender.sendto(json.dumps(packet, separators=(",", ":")).encode("ascii"), destination)

        now = time.monotonic()
        if now - last_status >= 5:
            print(f"Forwarded {received} live ADS-B frames to the viewer.", flush=True)
            last_status = now


# Reject nonfinite arguments before they reach the receiver position calculations
def finite_number(value):
    number = float(value)
    if not math.isfinite(number):
        raise argparse.ArgumentTypeError("value must be finite")
    return number


# Set up the decoder and viewer using the receiver and network options
def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--device", default="0", help="RTL-SDR index or serial (default: 0)")
    parser.add_argument("--gain", default="auto", help="readsb tuner gain in dB, or auto")
    parser.add_argument("--decoder-port", type=port_number, default=30002)
    parser.add_argument("--existing-decoder", action="store_true", help="use readsb already listening locally")
    parser.add_argument("--udp-port", type=port_number, default=5005)
    parser.add_argument("--web-port", type=port_number, default=8080)
    parser.add_argument("--lat", type=finite_number, default=ITHACA_LAT, help="radar center latitude (default: Ithaca)")
    parser.add_argument("--lon", type=finite_number, default=ITHACA_LON, help="radar center longitude (default: Ithaca)")
    parser.add_argument("--range-mi", type=finite_number, default=DETECTION_RADIUS_MI)
    parser.add_argument("--forward-host", type=ipaddress.IPv4Address, help="also relay raw packets to the Pico")
    parser.add_argument("--forward-port", type=port_number, default=5005)
    args = parser.parse_args()
    if not -90 <= args.lat <= 90 or not -180 <= args.lon <= 180 or args.range_mi <= 0:
        parser.error("latitude, longitude, or range is outside its valid range")
    if args.forward_host is not None and (
        args.forward_host.is_unspecified
        or (args.forward_host.is_loopback and args.forward_port == args.udp_port)
    ):
        parser.error("the forwarding destination must differ from the local UDP listener")

    decoder = None if args.existing_decoder else shutil.which("readsb")
    if not args.existing_decoder and decoder is None:
        parser.error("readsb is required. On macOS, install it with: brew install readsb")

    try:
        # Close the sockets and stop only the child processes that this launcher started
        with ExitStack() as resources:
            processes = []
            if decoder:
                # Check the port before opening the SDR in case another decoder is already listening
                with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as probe:
                    probe.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
                    probe.bind(("127.0.0.1", args.decoder_port))
                # Keep the decoder on loopback and ask for the received bits without error correction
                command = [
                    decoder, "--device-type", "rtlsdr", "--device", args.device,
                    "--gain", args.gain, "--quiet", "--net",
                    "--net-bind-address", "127.0.0.1",
                    "--net-ro-port", str(args.decoder_port),
                    "--net-verbatim", "--no-fix",
                ]
                process = subprocess.Popen(command)
                resources.callback(terminate, process)
                processes.append(("readsb", process))

            # The viewer receives our local datagrams and can relay them to the Pico if requested
            viewer = Path(__file__).with_name("adsb_udp_viewer.py")
            command = [
                sys.executable, "-B", str(viewer),
                "--udp-port", str(args.udp_port), "--web-port", str(args.web_port),
                "--lat", str(args.lat), "--lon", str(args.lon),
                "--range-mi", str(args.range_mi), "--position-ttl", "30",
            ]
            if args.forward_host is not None:
                command.extend(["--forward-host", str(args.forward_host), "--forward-port", str(args.forward_port)])
            process = subprocess.Popen(command)
            resources.callback(terminate, process)
            processes.append(("UDP viewer", process))

            connection = resources.enter_context(connect_decoder(args.decoder_port, processes))
            sender = resources.enter_context(socket.socket(socket.AF_INET, socket.SOCK_DGRAM))
            print(f"Live SDR feed → http://127.0.0.1:{args.web_port}", flush=True)
            print(f"Radar centered at {args.lat}, {args.lon}, radius {args.range_mi:g} mi.", flush=True)
            forward_frames(connection, sender, ("127.0.0.1", args.udp_port), processes)
    except (OSError, RuntimeError) as error:
        parser.exit(1, f"Live SDR error: {error}\n")
    except KeyboardInterrupt:
        print("\nStopped live SDR feed.", flush=True)


if __name__ == "__main__":
    main()
