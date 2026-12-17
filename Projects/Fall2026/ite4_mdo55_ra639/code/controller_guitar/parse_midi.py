"""
parse_midi.py - turns every MIDI file in midi/ into songs.h

    guitar_zero/
        guitar_zero.c
        parse_midi.py      <- this script
        songs.h            <- written by this script
        midi/              <- put your .mid files here

Run:   python parse_midi.py      (needs: pip install mido)
Then rebuild and flash the Pico.

Songs appear in the menu in file-name order. The title comes from the file name:
a leading number is dropped and underscores become spaces, so
"02_super_mario.mid" shows as "Super Mario".

Every note is kept for the music the page plays. Only the melody becomes notes to hit.
"""

import os
import sys

try:
    import mido
except ImportError:
    sys.exit("mido is missing: run   pip install mido")

HERE = os.path.dirname(os.path.abspath(__file__))
MIDI_DIR = os.path.join(HERE, 'midi')
OUT_FILE = os.path.join(HERE, 'songs.h')

# Optional: only use some tracks of a file (the script prints the track list).
# By default every track is used and the melody is found automatically.
TRACKS = {}            # e.g. {'02_super_mario.mid': [1, 2]}

# Difficulties, easiest first:
#   name, frets used, min ms between notes, max frets in a chord, strum needed
# EASY and MEDIUM get the same notes; MEDIUM also needs a strum (joystick up or down).
DIFFICULTIES = [
    ('EASY',   4, 300, 1, False),
    ('MEDIUM', 4, 300, 1, True),
    ('HARD',   5, 0,   2, True),
]

CHORD_RANGE = 11       # a chord only uses notes less than an octave below the melody


# ---------- reading the MIDI file ----------

def tempo_map(mid):
    """(tick, microseconds per beat) for every tempo change, in any track."""
    tempos = sorted((tick, msg.tempo) for track in mid.tracks
                    for tick, msg in absolute(track) if msg.type == 'set_tempo')
    if not tempos or tempos[0][0] != 0:
        tempos.insert(0, (0, 500000))  # MIDI default: 120 BPM
    return tempos


def absolute(track):
    """(absolute tick, message) for each message of a track."""
    tick = 0
    for msg in track:
        tick += msg.time
        yield tick, msg


def to_ms(tick, tempos, tpb):
    ms = 0.0
    for i, (start, tempo) in enumerate(tempos):
        end = tempos[i + 1][0] if i + 1 < len(tempos) else None
        if end is not None and tick > end:
            ms += mido.tick2second(end - start, tpb, tempo) * 1000
        else:
            return ms + mido.tick2second(tick - start, tpb, tempo) * 1000
    return ms


def read_notes(mid, tracks):
    """List of (start_tick, end_tick, pitch), sorted by start, highest pitch first."""
    notes = []
    for ti in tracks:
        sounding = {}
        for tick, msg in absolute(mid.tracks[ti]):
            if msg.type not in ('note_on', 'note_off') or msg.channel == 9:  # channel 10 = drums
                continue
            key = (msg.channel, msg.note)
            if msg.type == 'note_on' and msg.velocity > 0:
                if key in sounding:
                    notes.append((sounding[key], tick, msg.note))
                sounding[key] = tick
            elif key in sounding:  # note_off, or note_on with velocity 0
                notes.append((sounding.pop(key), tick, msg.note))
    notes = sorted(set(n for n in notes if n[1] > n[0]), key=lambda n: (n[0], -n[2]))
    return notes


# ---------- choosing the notes to hit ----------

def chords_of(starts):
    """Groups of note indices that start together."""
    groups = []
    for i, s in enumerate(starts):
        if groups and starts[groups[-1][0]] == s:
            groups[-1].append(i)
        else:
            groups.append([i])
    return groups


def melody(groups, starts, ends, pitch):
    """Groups whose top note is the highest thing sounding at that moment."""
    keep = []
    for g in groups:
        s, top = starts[g[0]], pitch[g[0]]
        ringing = [pitch[j] for j in range(g[0]) if ends[j] > s + 30]
        if not ringing or top >= max(ringing):
            keep.append(g)
    return keep


def frets_for(tune, pitch, n):
    """Fret per note (n frets): up the scale moves right, down moves left, a repeat stays."""
    tops = [pitch[g[0]] for g in tune]
    lo, hi = min(tops), max(tops)
    home = lambda p: max(0, min((p - lo) * n // (hi - lo + 1), n - 1))
    fret = {}
    prev_p = prev_f = None
    for g in tune:
        p = pitch[g[0]]
        if prev_p is None:
            f = home(p)
        elif p == prev_p:
            f = prev_f
        else:
            f = prev_f + (1 if abs(p - prev_p) <= 4 else 2) * (1 if p > prev_p else -1)
            if not 0 <= f < n:                       # ran off the edge: restart near home
                f = home(p)
                if f == prev_f:
                    f = prev_f - 1 if p > prev_p and prev_f > 0 else min(prev_f + 1, n - 1)
            if abs(f - home(p)) > n // 2:            # don't drift too far from home
                f += 1 if home(p) > f else -1
        fret[g[0]] = f
        used = {f}
        for i in g[1:]:                              # chord notes next to the top note
            if p - pitch[i] > CHORD_RANGE:
                continue
            for off in (-1, -2, 1, 2, -3, 3, -4, 4):
                if 0 <= f + off < n and f + off not in used:
                    fret[i] = f + off
                    used.add(f + off)
                    break
        prev_p, prev_f = p, f
    return fret


def difficulty_masks(tune, starts, frets):
    """mask[i] bit d set = note i is hit on difficulty d."""
    mask = {}
    for d, (_, nfrets, gap, max_chord, _) in enumerate(DIFFICULTIES):
        last = None
        for g in tune:
            if last is not None and starts[g[0]] - last < gap:
                continue
            used = set()
            for i in g:
                f = frets[nfrets].get(i)
                if f is None or f in used:
                    continue
                used.add(f)
                mask[i] = mask.get(i, 0) | 1 << d
                if len(used) == max_chord:
                    break
            last = starts[g[0]]
    return mask


# ---------- one song ----------

def title_of(fname):
    name = os.path.splitext(fname)[0]
    name = name.lstrip('0123456789').lstrip('_- ') or name
    return ' '.join(w[:1].upper() + w[1:] for w in name.replace('_', ' ').replace('-', ' ').split())


def c_name(fname):
    name = ''.join(c if c.isalnum() else '_' for c in os.path.splitext(fname)[0]).lower()
    return 's_' + name


def convert(fname):
    mid = mido.MidiFile(os.path.join(MIDI_DIR, fname))
    print(f"{fname}: {mid.length:.0f} s, {len(mid.tracks)} tracks")
    for i, track in enumerate(mid.tracks):
        count = sum(1 for m in track if m.type == 'note_on' and m.velocity > 0)
        if count:
            print(f"    track {i}: {track.name!r} ({count} notes)")

    notes = read_notes(mid, TRACKS.get(fname, range(len(mid.tracks))))
    if not notes:
        sys.exit(f"{fname}: no notes found")

    tempos, tpb = tempo_map(mid), mid.ticks_per_beat
    starts = [round(to_ms(s, tempos, tpb)) for s, _, _ in notes]
    ends = [round(to_ms(e, tempos, tpb)) for _, e, _ in notes]
    pitch = [p for _, _, p in notes]

    tune = melody(chords_of(starts), starts, ends, pitch)
    frets = {n: frets_for(tune, pitch, n) for n in {d[1] for d in DIFFICULTIES}}
    mask = difficulty_masks(tune, starts, frets)

    rows = [(starts[i], min(max(ends[i] - starts[i], 1), 65535), pitch[i], mask.get(i, 0),
             frets[4].get(i, 0), frets[5].get(i, 0)) for i in range(len(notes))]
    counts = [sum(1 for m in mask.values() if m >> d & 1) for d in range(len(DIFFICULTIES))]
    print("    -> " + ", ".join(f"{d[0].lower()} {c}" for d, c in zip(DIFFICULTIES, counts)) + " notes to hit")
    return dict(name=c_name(fname), title=title_of(fname), rows=rows, length=max(ends), counts=counts)


# ---------- songs.h ----------

def write_header(songs):
    nd = len(DIFFICULTIES)
    out = [
        "// songs.h - written by parse_midi.py from the files in midi/. Don't edit by hand.",
        "#ifndef SONGS_H", "#define SONGS_H", "", "#include <stdint.h>", "#include <stdbool.h>", "",
        "enum { " + ", ".join(f"{d[0]} = {i}" for i, d in enumerate(DIFFICULTIES)) + f", NUM_DIFFICULTIES = {nd} }};",
        "static const char *const DIFF_NAME[NUM_DIFFICULTIES] = { " + ", ".join(f'"{d[0]}"' for d in DIFFICULTIES) + " };",
        "static const uint8_t DIFF_FRETS[NUM_DIFFICULTIES] = { " + ", ".join(str(d[1]) for d in DIFFICULTIES) + " };",
        "static const bool DIFF_STRUM[NUM_DIFFICULTIES] = { " + ", ".join('true' if d[4] else 'false' for d in DIFFICULTIES) + " };",
        "",
        "// one note: start_ms, dur_ms, MIDI pitch, mask (bit d = hit on difficulty d), fret with 4 / 5 frets",
        "typedef struct { uint32_t start_ms; uint16_t dur_ms; uint8_t pitch, mask, fret4, fret5; } note_t;",
        "",
        "typedef struct { const char *title; const note_t *notes; uint16_t len; uint32_t length_ms; uint16_t count[NUM_DIFFICULTIES]; } song_t;",
        "",
    ]
    for s in songs:
        out.append(f"// {s['title']}")
        out.append(f"static const note_t {s['name']}[{len(s['rows'])}] = {{")
        out += [f"    {{{r[0]}, {r[1]}, {r[2]}, 0x{r[3]:x}, {r[4]}, {r[5]}}}," for r in s['rows']]
        out += ["};", ""]
    out.append(f"#define NUM_SONGS {len(songs)}")
    out.append(f"#define MAX_SONG_LEN {max(len(s['rows']) for s in songs)}")
    out.append("static const song_t SONGS[NUM_SONGS] = {")
    for s in songs:
        title = s['title'].replace('\\', '\\\\').replace('"', '\\"')
        out.append(f"    {{\"{title}\", {s['name']}, {len(s['rows'])}, {s['length']}, {{{', '.join(map(str, s['counts']))}}}}},")
    out += ["};", "", "#endif", ""]
    with open(OUT_FILE, 'w') as f:
        f.write("\n".join(out))


def main():
    if not os.path.isdir(MIDI_DIR):
        sys.exit(f"No midi folder at {os.path.abspath(MIDI_DIR)}")
    files = sorted(f for f in os.listdir(MIDI_DIR) if f.lower().endswith(('.mid', '.midi')))
    if not files:
        sys.exit(f"No .mid files in {os.path.abspath(MIDI_DIR)}")
    songs = [convert(f) for f in files]
    write_header(songs)
    print(f"\nWrote {len(songs)} song(s) to {os.path.abspath(OUT_FILE)}")


if __name__ == '__main__':
    main()
