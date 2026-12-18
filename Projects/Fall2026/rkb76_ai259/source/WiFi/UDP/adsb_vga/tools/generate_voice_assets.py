#!/usr/bin/env python3
"""Generate the bundled 8 kHz unsigned PCM vocabulary for offline Pico speech.

Normal firmware builds use the committed assets and need no speech software.
Import recordings with --wav-dir, or synthesize with macOS `say` or espeak.
Use --list-clips for the required filenames and spoken text.
"""
import argparse
import json
from pathlib import Path
import shutil
import struct
import subprocess
import tempfile
import wave

RATE = 8000
CATALOG = [
    ("NOW_TRACKING", "Now tracking"), ("CALLSIGN", "callsign"),
    ("ICAO", "I C A O address"), ("CATEGORY", "category"),
    ("WAKE_CATEGORY", "wake turbulence category"),
    ("AT_ALTITUDE", "at altitude"), ("FEET", "feet"),
    ("UNKNOWN", "unknown"), ("ALTITUDE_UNKNOWN", "altitude unknown"),
    ("MINUS", "minus"), ("HUNDRED", "hundred"), ("THOUSAND", "thousand"),
    ("LIGHT", "light"), ("MEDIUM_ONE", "medium one"),
    ("MEDIUM_TWO", "medium two"), ("HIGH_VORTEX", "high vortex aircraft"),
    ("HEAVY", "heavy"), ("HIGH_PERFORMANCE", "high performance aircraft"),
    ("ROTORCRAFT", "rotorcraft"), ("GLIDER", "glider"),
    ("LIGHTER_THAN_AIR", "lighter than air"), ("PARACHUTIST", "parachutist"),
    ("ULTRALIGHT", "ultralight"), ("UNMANNED", "unmanned aircraft"),
    ("SPACE_VEHICLE", "space vehicle"), ("SURFACE_EMERGENCY", "surface emergency vehicle"),
    ("SURFACE_SERVICE", "surface service vehicle"), ("GROUND_OBSTRUCTION", "ground obstruction"),
]
NATO = ["Alpha", "Bravo", "Charlie", "Delta", "Echo", "Foxtrot", "Golf", "Hotel",
        "India", "Juliet", "Kilo", "Lima", "Mike", "November", "Oscar", "Papa",
        "Quebec", "Romeo", "Sierra", "Tango", "Uniform", "Victor", "Whiskey",
        "X-ray", "Yankee", "Zulu"]
CATALOG += [(f"LETTER_{chr(65+i)}", word) for i, word in enumerate(NATO)]
NUMBERS = ["zero", "one", "two", "three", "four", "five", "six", "seven", "eight", "nine",
           "ten", "eleven", "twelve", "thirteen", "fourteen", "fifteen", "sixteen",
           "seventeen", "eighteen", "nineteen", "twenty", "thirty", "forty", "fifty",
           "sixty", "seventy", "eighty", "ninety"]
CATALOG += [(f"NUMBER_{i}", text) for i, text in enumerate(NUMBERS)]


def pcm_clip(path):
    with wave.open(str(path), "rb") as f:
        if (f.getnchannels(), f.getsampwidth(), f.getframerate(), f.getcomptype()) != (1, 2, RATE, "NONE"):
            raise ValueError(f"Expected uncompressed mono 16-bit PCM WAV at {RATE} Hz: {path}")
        raw = f.readframes(f.getnframes())
        if len(raw) != f.getnframes()*2:
            raise ValueError(f"Truncated WAV data: {path}")
    samples = list(struct.unpack(f"<{len(raw)//2}h", raw))
    audible = [i for i, value in enumerate(samples) if abs(value) > 200]
    if not audible:
        raise ValueError(f"No audible speech (empty, silent, or too quiet): {path}")
    margin = RATE*30//1000
    samples = samples[max(0, audible[0]-margin):min(len(samples), audible[-1]+margin+1)]
    gain = min(4, 26000/max(abs(value) for value in samples))
    fade = RATE*5//1000
    for i in range(len(samples)):
        envelope = min(1, i/fade, (len(samples)-1-i)/fade)
        samples[i] = max(0, min(255, round(samples[i]*gain*envelope/256)+128))
    return bytes(samples)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    source = parser.add_mutually_exclusive_group()
    source.add_argument("--backend", choices=("say", "espeak"), help="synthesize speech (default: say if available, otherwise espeak)")
    source.add_argument("--wav-dir", type=Path, help="import a complete set of NAME.wav recordings; see --list-clips")
    parser.add_argument("--list-clips", action="store_true", help="print required WAV filenames and spoken text, then exit")
    parser.add_argument("--voice", help="backend voice name; defaults to Samantha or en-us")
    parser.add_argument("--output-dir", type=Path, default=Path(__file__).resolve().parents[1]/"voice_assets",
                        help="generated asset directory (default: firmware voice_assets)")
    args = parser.parse_args()
    if args.list_clips:
        for name, text in CATALOG:
            print(f"{name}.wav\t{text}")
        return
    if args.wav_dir is not None and args.voice is not None:
        parser.error("--voice applies only to synthesized speech")
    destination = args.output_dir
    args.backend = "wav" if args.wav_dir is not None else args.backend or ("say" if shutil.which("say") else "espeak")
    program = None
    if args.backend == "wav":
        if not args.wav_dir.is_dir():
            parser.error(f"Recordings directory does not exist: {args.wav_dir}")
        missing = [f"{name}.wav" for name, _ in CATALOG if not (args.wav_dir/f"{name}.wav").is_file()]
        if missing:
            parser.error("Missing recordings:\n  " + "\n  ".join(missing))
    else:
        program = shutil.which("say") if args.backend == "say" else shutil.which("espeak-ng") or shutil.which("espeak")
    if args.backend != "wav" and not program:
        parser.error(f"Speech backend {args.backend!r} is not installed")
    voice = "recorded" if args.backend == "wav" else args.voice or ("Samantha" if args.backend == "say" else "en-us")
    bank, clips = bytearray(), []
    with tempfile.TemporaryDirectory(prefix="adsb-voice-") as temporary:
        for index, (name, text) in enumerate(CATALOG):
            path = Path(temporary)/f"{index}.wav"
            if args.backend == "wav":
                path = args.wav_dir/f"{name}.wav"
            elif args.backend == "say":
                command = [program, "-v", voice, "-r", "185", "--file-format=WAVE",
                           f"--data-format=LEI16@{RATE}", "-o", str(path), text]
                subprocess.run(command, check=True, capture_output=True)
            else:
                # espeak WAV output is 22050 Hz; linearly resample to 8 kHz.
                subprocess.run([program, "-v", voice, "-s", "185", "-w", str(path), text], check=True)
                with wave.open(str(path), "rb") as f:
                    input_rate = f.getframerate()
                    raw = f.readframes(f.getnframes())
                values = struct.unpack(f"<{len(raw)//2}h", raw)
                output = []
                for i in range(int(len(values)*RATE/input_rate)):
                    position = i*input_rate/RATE
                    a = int(position)
                    b = min(a+1, len(values)-1)
                    output.append(round(values[a]+(values[b]-values[a])*(position-a)))
                with wave.open(str(path), "wb") as f:
                    f.setparams((1, 2, RATE, 0, "NONE", "not compressed"))
                    f.writeframes(struct.pack(f"<{len(output)}h", *output))
            try:
                clip = pcm_clip(path)
            except (OSError, ValueError, wave.Error, EOFError) as error:
                parser.error(f"Cannot import {path}: {error}")
            clips.append({"name": name, "text": text, "offset": len(bank), "length": len(clip)})
            bank.extend(clip)
            print(f"{index+1}/{len(CATALOG)} {name}: {len(clip)} samples", flush=True)
    # Validate every clip before replacing any existing firmware assets.
    destination.mkdir(parents=True, exist_ok=True)
    (destination/"speech.u8").write_bytes(bank)
    manifest = {"sample_rate": RATE, "format": "unsigned 8-bit PCM mono", "backend": args.backend,
                "voice": voice, "clips": clips, "bytes": len(bank)}
    (destination/"manifest.json").write_text(json.dumps(manifest, indent=2)+"\n")
    lines = ["/* Generated by tools/generate_voice_assets.py; do not edit. */", "#ifndef VOICE_CLIPS_H",
             "#define VOICE_CLIPS_H", "#include <stdint.h>", f"#define VOICE_SAMPLE_RATE {RATE}u",
             f"#define VOICE_BANK_BYTES {len(bank)}u", "typedef enum {"]
    lines += [f"    VOICE_{clip['name']} = {i}," for i, clip in enumerate(clips)]
    lines += ["    VOICE_CLIP_COUNT", "} voice_token_t;",
              "typedef struct { uint32_t offset, length; const char *text; } voice_clip_t;",
              "static const voice_clip_t voice_clips[VOICE_CLIP_COUNT] = {"]
    lines += [f"    {{{clip['offset']}u, {clip['length']}u, {json.dumps(clip['text'])}}}," for clip in clips]
    lines += ["};", "#endif", ""]
    (destination/"voice_clips.h").write_text("\n".join(lines))
    print(f"Wrote {len(bank):,} bytes of bundled speech.")


if __name__ == "__main__":
    main()
