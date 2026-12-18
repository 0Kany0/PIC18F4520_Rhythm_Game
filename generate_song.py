"""Convert a monophonic PPQN MIDI file to Song/SongData.h at fixed 130 BPM.

Run python generate_song.py for fresh lanes, or pass --seed N to replay a chart.
The source MIDI is left intact. No third-party packages are required.
"""
import argparse
from io import BytesIO
from pathlib import Path
import random
import secrets
import struct

ROOT = Path(__file__).resolve().parent
BPM = 130
LEAD_MS = 1050
LANE_GAP_MS = 300


def take(stream, n):
    data = stream.read(n)
    if len(data) != n:
        raise ValueError("Truncated MIDI data")
    return data


def chunk(stream, tag):
    if take(stream, 4) != tag:
        raise ValueError(f"Expected MIDI chunk {tag!r}")
    return take(stream, int.from_bytes(take(stream, 4), "big"))


def varlen(stream):
    value = 0
    for _ in range(4):
        b = take(stream, 1)[0]
        value = (value << 7) | (b & 127)
        if b < 128:
            return value
    raise ValueError("Invalid MIDI variable-length quantity")


def read_track(data):
    stream = BytesIO(data)
    tick, running = 0, None
    active = {}
    while stream.tell() < len(data):
        tick += varlen(stream)
        status = take(stream, 1)[0]
        if status < 128:
            if running is None:
                raise ValueError("Missing MIDI running status")
            stream.seek(-1, 1)
            status = running
        if status == 0xFF:
            running = None
            meta = take(stream, 1)[0]
            take(stream, varlen(stream))  # Ignore tempo: use the requested BPM.
            if meta == 0x2F:
                break
            continue
        if status in (0xF0, 0xF7):
            running = None
            take(stream, varlen(stream))
            continue
        if status >= 0xF0:
            raise ValueError(f"Unsupported MIDI status {status:#x}")
        running = status
        kind = status >> 4
        payload = take(stream, 1 if kind in (12, 13) else 2)
        if max(payload) >= 128:
            raise ValueError("Invalid MIDI data byte")
        if kind not in (8, 9):
            continue
        pitch, velocity = payload
        key = (status & 15, pitch)
        if kind == 9 and velocity:
            if key in active:
                raise ValueError(f"Repeated note-on at tick {tick}")
            active[key] = tick
        elif key in active:  # Note-off or zero-velocity note-on.
            yield active.pop(key), tick, pitch
    if active:
        raise ValueError("Missing note-off at end of track")


def music_events(path):
    with path.open("rb") as stream:
        fmt, tracks, ppqn = struct.unpack(">HHH", chunk(stream, b"MThd"))
        if fmt not in (0, 1) or not 0 < ppqn < 32768:
            raise ValueError("Expected MIDI format 0 or 1 with PPQN timing")
        notes = sorted(note for _ in range(tracks)
                       for note in read_track(chunk(stream, b"MTrk")))
    if not 1 <= len(notes) <= 65535:
        raise ValueError("Expected 1..65535 notes")

    def ms(tick):
        # Round absolute start and end ticks separately to avoid cumulative drift.
        scale = BPM * ppqn
        return LEAD_MS + (tick * 60000 + scale // 2) // scale

    events = []
    last_end = 0
    for start, end, pitch in notes:
        if start < last_end:
            raise ValueError(f"Overlapping notes at tick {start}: use a single melody")
        t = ms(start)
        duration = ms(end) - t
        if not 1 <= duration <= 65535 or t + duration >= 2**31:
            raise ValueError(f"Time outside firmware range at tick {start}")
        hz = round(440 * 2 ** ((pitch - 69) / 12))
        events.append((t, duration, hz))
        last_end = end
    return events


def render(events, seed):
    rng = random.Random(seed)
    available = [0] * 4
    lines = ["#ifndef RHYTHM_GAME_SONG_DATA_H", "#define RHYTHM_GAME_SONG_DATA_H",
             "", '#include "SongTypes.h"', "",
             f"/* generate_song.py | BPM {BPM} | lead {LEAD_MS} ms | --seed {seed} */",
             "static const Note chart[] = {"]
    for t, _, _ in events:
        lanes = [i for i in range(4) if available[i] <= t]
        if not lanes:
            raise ValueError(f"No lane available at {t} ms within the 300 ms rule")
        lane = rng.choice(lanes)
        available[lane] = t + LANE_GAP_MS
        lines.append(f"    {{{t}UL, {lane}u}},")
    lines += ["};", "", "#define NOTE_COUNT (sizeof(chart) / sizeof(chart[0]))",
              "", "static const MusicEvent music[] = {"]
    lines.extend(f"    {{{t}UL, {duration}u, {hz}u}}," for t, duration, hz in events)
    lines += ["};", "", "#define MUSIC_EVENT_COUNT (sizeof(music) / sizeof(music[0]))",
              "", "#endif", ""]
    return "\n".join(lines)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("midi", nargs="?", type=Path, default=ROOT / "I can't wait.mid")
    parser.add_argument("--seed", type=int, default=secrets.randbits(32))
    args = parser.parse_args()
    output = ROOT / "Song" / "SongData.h"
    try:
        events = music_events(args.midi)
        header = render(events, args.seed)
        with output.open("w", encoding="ascii", newline="\n") as target:
            target.write(header)
    except (OSError, ValueError, struct.error) as exc:
        parser.error(str(exc))
    print(f"{output}: {len(events)} notes, {len(events)} events, {BPM} BPM, "
          f"seed {args.seed}, {sum(hz < 245 for _, _, hz in events)} below 245 Hz")
