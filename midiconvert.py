#!/usr/bin/env python3
"""
midi2drsstc.py - convert a MIDI file into a ToneDataEntry array for a
3 channel polyphonic DRSSTC interrupter.

    typedef struct { u32_t usSinceLast; u8_t channel; u16_t freq; } ToneDataEntry;

Usage:
    pip install mido
    python midi2drsstc.py song.mid                 # prints to stdout
    python midi2drsstc.py song.mid -o song.inc     # writes to file
    python midi2drsstc.py song.mid --name mySong --transpose -12

Timing:
    default      usSinceLast = delay BEFORE this entry runs (since previous entry)
    --delay-after usSinceLast = delay AFTER this entry runs, before the next one
"""
import argparse
import math
import os
import re
import struct
import sys

import mido

MIN_FREQ = 16
MAX_FREQ = 1000
CHANNELS = 3


def note_to_freq(note):
    return 440.0 * 2 ** ((note - 69) / 12.0)


def fit_freq(freq, mode):
    """Bring freq into [MIN_FREQ, MAX_FREQ]. Returns int or None if dropped."""
    if MIN_FREQ <= round(freq) <= MAX_FREQ:
        return int(round(freq))
    if mode == "drop":
        return None
    while freq > MAX_FREQ:
        freq /= 2
    while freq < MIN_FREQ:
        freq *= 2
    return int(round(freq))


def midi_to_events(path, args):
    """Return list of (time_us, channel, freq) with voice allocation done."""
    mid = mido.MidiFile(path)

    voices = [None] * CHANNELS      # each: (midi_note, start_seq) or None
    last_freq = [None] * CHANNELS   # last frequency each channel played
    events = []
    seq = 0
    t_us = 0.0
    dropped = 0
    stolen = 0

    for msg in mid:                 # iterating yields delta time in seconds, tempo aware
        t_us += msg.time * 1_000_000
        if msg.type not in ("note_on", "note_off"):
            continue
        if msg.channel == 9 and not args.drums:
            continue                # skip percussion
        if args.midi_channels and msg.channel not in args.midi_channels:
            continue

        is_on = msg.type == "note_on" and msg.velocity > 0
        note = msg.note
        t = int(round(t_us))

        if not is_on:
            for v in range(CHANNELS):
                if voices[v] and voices[v][0] == note:
                    voices[v] = None
                    events.append((t, v, 0))
                    break
            continue

        # note on
        if any(v and v[0] == note for v in voices):
            continue                # same note already sounding

        freq = fit_freq(note_to_freq(note + args.transpose), args.out_of_range)
        if freq is None:
            dropped += 1
            continue

        free_list = [i for i in range(CHANNELS) if voices[i] is None]
        if args.alloc == "sticky" and free_list:
            # keep each channel in its own pitch range (bass stays on one channel,
            # melody on another) instead of always grabbing the lowest free index
            def dist(i):
                if last_freq[i] is None:
                    return (1, i)               # untouched channel: use only as a fallback
                return (0, abs(math.log2(freq / last_freq[i])), i)
            free = min(free_list, key=dist)
        else:
            free = free_list[0] if free_list else None
        if free is None:
            if args.overflow == "drop":
                dropped += 1
                continue
            if args.overflow == "oldest":
                free = min(range(CHANNELS), key=lambda i: voices[i][1])
            else:  # "lowest": steal lowest note, unless new note is lower still
                low = min(range(CHANNELS), key=lambda i: voices[i][0])
                if voices[low][0] > note:
                    dropped += 1
                    continue
                free = low
            stolen += 1

        voices[free] = (note, seq)
        last_freq[free] = freq
        seq += 1
        events.append((t, free, freq))

    # silence anything still ringing at the end
    for v in range(CHANNELS):
        if voices[v]:
            events.append((int(round(t_us)), v, 0))

    # same time + same channel: only the last event matters (off followed by on)
    cleaned = []
    for ev in events:
        if cleaned and cleaned[-1][0] == ev[0]:
            cleaned = [e for e in cleaned if not (e[0] == ev[0] and e[1] == ev[1])]
        cleaned.append(ev)

    return cleaned, dropped, stolen


def to_entries(events, delay_after, min_delay):
    if not events:
        return []
    # Schedule every event at least min_delay after the previous one. Events pushed
    # later than their true time get absorbed by the following gaps, so the
    # music doesn't drift (e.g. a chord of 3 notes spreads over 3*min_delay us).
    sched, cur = [], 0
    for t, _, _ in events:
        cur += max(min_delay, t - cur)
        sched.append(cur)

    out = []
    if not delay_after:
        prev = 0
        for s, (_, ch, f) in zip(sched, events):
            out.append((s - prev, ch, f))
            prev = s
    else:
        for i, (_, ch, f) in enumerate(events):
            gap = sched[i + 1] - sched[i] if i + 1 < len(sched) else min_delay
            out.append((gap, ch, f))
    return out


# ---- track file format (.tsq), little endian, meant to be uploaded to the ESP's filesystem ----
#   offset 0   4 bytes   magic "TSQ1"
#   offset 4   u32       entry count N
#   offset 8   N * 7     packed entries: u32 usSinceLast, u8 channel, u16 freq
TRACK_MAGIC = b"TSQ1"
TRACK_EXT = ".tsq"


def write_track(path, entries):
    payload = b"".join(struct.pack("<IBH", us, ch, f) for us, ch, f in entries)
    with open(path, "wb") as fh:
        fh.write(TRACK_MAGIC + struct.pack("<I", len(entries)) + payload)


def expand_inputs(paths):
    out = []
    for p_ in paths:
        if os.path.isdir(p_):
            out += sorted(os.path.join(p_, f) for f in os.listdir(p_)
                          if f.lower().endswith((".mid", ".midi")))
        else:
            out.append(p_)
    return out


def unique_name(path, used):
    """Short, filesystem-safe track name (max 24 chars, [a-z0-9_-])."""
    stem = os.path.splitext(os.path.basename(path))[0].lower()
    base = re.sub(r"[^a-z0-9_-]+", "_", stem).strip("_")[:24] or "track"
    name, n = base, 2
    while name in used:
        suffix = f"_{n}"
        name, n = base[:24 - len(suffix)] + suffix, n + 1
    used.add(name)
    return name


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("midi", nargs="+", help="MIDI file(s) and/or folder(s) containing .mid files")
    p.add_argument("--bin-dir", help="write one binary track file (.tsq) per MIDI into this folder "
                                     "(e.g. your PlatformIO 'data' folder) instead of C text")
    p.add_argument("-o", "--output", help="write C text to file instead of stdout")
    p.add_argument("--name", default="sequence", help="C array name (default: sequence)")
    p.add_argument("--transpose", type=int, default=0, help="transpose in semitones")
    p.add_argument("--out-of-range", choices=["fold", "drop"], default="fold",
                   help="notes outside 16-1000Hz: shift by octaves (fold) or skip (drop)")
    p.add_argument("--overflow", choices=["oldest", "lowest", "drop"], default="oldest",
                   help="when >3 notes at once: steal oldest voice, steal lowest voice, "
                        "or ignore the new note")
    p.add_argument("--alloc", choices=["sticky", "first"], default="sticky",
                   help="channel choice for a new note: sticky = free channel whose last note "
                        "was closest in pitch (default), first = lowest free channel")
    p.add_argument("--midi-channels", type=int, nargs="*",
                   help="only use these MIDI channels (0-15)")
    p.add_argument("--drums", action="store_true", help="include MIDI channel 10 (percussion)")
    p.add_argument("--min-delay", type=int, default=10,
                   help="minimum usSinceLast in microseconds (default: 10)")
    p.add_argument("--delay-after", action="store_true",
                   help="usSinceLast is the wait after the entry instead of before it")
    args = p.parse_args()

    inputs = expand_inputs(args.midi)
    if not inputs:
        p.error("no MIDI files found")

    if args.bin_dir:
        os.makedirs(args.bin_dir, exist_ok=True)
        used = set()
        for path in inputs:
            events, dropped, stolen = midi_to_events(path, args)
            entries = to_entries(events, args.delay_after, args.min_delay)
            out = os.path.join(args.bin_dir, unique_name(path, used) + TRACK_EXT)
            write_track(out, entries)
            secs = sum(e[0] for e in entries) / 1e6
            print(f"{out}: {len(entries)} entries, {secs:.1f}s, {os.path.getsize(out)} bytes, "
                  f"{dropped} dropped, {stolen} stolen")
        return

    if len(inputs) != 1:
        p.error("several inputs need --bin-dir")
    args.midi = inputs[0]

    events, dropped, stolen = midi_to_events(args.midi, args)
    entries = to_entries(events, args.delay_after, args.min_delay)

    lines = [
        f"// generated from {args.midi}",
        f"// {len(entries)} entries, {dropped} notes dropped, {stolen} voices stolen",
        f"static ToneDataEntry {args.name}[] = {{",
    ]
    lines += [f"    {{{us}, {ch}, {f}}}," for us, ch, f in entries]
    lines.append("};")
    text = "\n".join(lines) + "\n"

    if args.output:
        with open(args.output, "w") as fh:
            fh.write(text)
        print(f"wrote {len(entries)} entries to {args.output}", file=sys.stderr)
    else:
        sys.stdout.write(text)

    if dropped or stolen:
        print(f"note: {dropped} notes dropped, {stolen} voices stolen (more than 3 simultaneous notes)",
              file=sys.stderr)


if __name__ == "__main__":
    main()