#!/usr/bin/env python3
"""
Convert MIDI files into binary .tsq tracks for the 3-channel interrupter.

Examples:
    python midiconvert.py song.mid
    python midiconvert.py song.mid --file tracks/song.tsq
    python midiconvert.py songs/ --dir ESP32/data
    python midiconvert.py song.mid --transpose -12

Without --file or --dir, a save dialog asks for a .tsq file (one input) or
destination directory (multiple inputs). The last destination directory is
remembered in the user's XDG config directory.

Timing:
    default      usSinceLast = delay BEFORE this entry runs (since previous entry)
    --delay-after usSinceLast = delay AFTER this entry runs, before the next one
"""
import argparse
import math
import os
import re
import shutil
import struct
import subprocess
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


def last_output_directory():
    config_home = os.environ.get(
        "XDG_CONFIG_HOME", os.path.join(os.path.expanduser("~"), ".config"))
    config_path = os.path.join(config_home, "midiconvert", "last_directory")
    try:
        with open(config_path, encoding="utf-8") as config_file:
            directory = config_file.read().strip()
    except FileNotFoundError:
        return os.path.expanduser("~")
    return directory if os.path.isdir(directory) else os.path.expanduser("~")


def remember_output_directory(directory):
    config_home = os.environ.get(
        "XDG_CONFIG_HOME", os.path.join(os.path.expanduser("~"), ".config"))
    config_directory = os.path.join(config_home, "midiconvert")
    os.makedirs(config_directory, exist_ok=True)
    config_path = os.path.join(config_directory, "last_directory")
    with open(config_path, "w", encoding="utf-8") as config_file:
        config_file.write(os.path.abspath(directory) + "\n")


def choose_output_destination(inputs):
    initial_directory = last_output_directory()
    is_file = len(inputs) == 1
    title = "Save converted track" if is_file else "Choose track output directory"
    initial_file = os.path.join(
        initial_directory, unique_name(inputs[0], set()) + TRACK_EXT)

    if sys.platform == "linux":
        zenity = shutil.which("zenity")
        if zenity:
            command = [zenity, "--file-selection", f"--title={title}"]
            if is_file:
                command.extend([
                    "--save",
                    "--confirm-overwrite",
                    f"--filename={initial_file}",
                    "--file-filter=Track files | *.tsq",
                ])
            else:
                command.extend([
                    "--directory",
                    f"--filename={initial_directory}{os.sep}",
                ])
            result = subprocess.run(command, capture_output=True, text=True)
            if result.returncode == 0:
                return ("file" if is_file else "dir", result.stdout.strip())
            if result.returncode == 1:
                return None
            raise RuntimeError(
                f"Could not open the Zenity save dialog: {result.stderr.strip()}")

        kdialog = shutil.which("kdialog")
        if kdialog:
            if is_file:
                command = [
                    kdialog, "--getsavefilename", initial_file, "*.tsq",
                    "--title", title,
                ]
            else:
                command = [
                    kdialog, "--getexistingdirectory", initial_directory,
                    "--title", title,
                ]
            result = subprocess.run(command, capture_output=True, text=True)
            if result.returncode == 0:
                return ("file" if is_file else "dir", result.stdout.strip())
            if result.returncode == 1:
                return None
            raise RuntimeError(
                f"Could not open the KDE save dialog: {result.stderr.strip()}")

    try:
        import tkinter as tk
        from tkinter import filedialog
    except ImportError as error:
        raise RuntimeError(
            "A graphical save dialog requires tkinter; install python3-tk "
            "or specify --file/-f or --dir/-d.") from error

    root = None
    try:
        root = tk.Tk()
        root.withdraw()
        if is_file:
            destination = filedialog.asksaveasfilename(
                parent=root,
                title=title,
                initialdir=initial_directory,
                initialfile=os.path.basename(initial_file),
                defaultextension=TRACK_EXT,
                filetypes=[("Track files", "*.tsq"), ("All files", "*")])
            return ("file", destination) if destination else None

        destination = filedialog.askdirectory(
            parent=root,
            title=title,
            initialdir=initial_directory,
            mustexist=False)
        return ("dir", destination) if destination else None
    except tk.TclError as error:
        raise RuntimeError(
            "Could not open a graphical save dialog; specify --file/-f "
            "or --dir/-d when running without a desktop session.") from error
    finally:
        if root is not None:
            root.destroy()


def with_track_extension(path):
    return path if path.lower().endswith(TRACK_EXT) else path + TRACK_EXT


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("midi", nargs="+", help="MIDI file(s) and/or folder(s) containing .mid files")
    output_group = p.add_mutually_exclusive_group()
    output_group.add_argument(
        "-f", "--file", dest="output_file",
        help="write one binary .tsq track to this file (requires one input MIDI)")
    output_group.add_argument(
        "-d", "--dir", dest="output_dir",
        help="write one binary .tsq track per MIDI into this directory")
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

    if args.output_file and len(inputs) != 1:
        p.error("--file/-f requires exactly one input MIDI; use --dir/-d for multiple inputs")

    output_kind = "file" if args.output_file else "dir" if args.output_dir else None
    output_destination = args.output_file or args.output_dir
    if output_destination is None:
        try:
            selected_destination = choose_output_destination(inputs)
        except RuntimeError as error:
            p.error(str(error))
        if selected_destination is None:
            return
        output_kind, output_destination = selected_destination

    if output_kind == "dir":
        os.makedirs(output_destination, exist_ok=True)
        used = set()
    else:
        output_destination = with_track_extension(output_destination)
        output_directory = os.path.dirname(os.path.abspath(output_destination))
        os.makedirs(output_directory, exist_ok=True)
        used = None

    for path in inputs:
        events, dropped, stolen = midi_to_events(path, args)
        entries = to_entries(events, args.delay_after, args.min_delay)
        if output_kind == "dir":
            output_path = os.path.join(
                output_destination, unique_name(path, used) + TRACK_EXT)
        else:
            output_path = output_destination
        write_track(output_path, entries)
        secs = sum(entry[0] for entry in entries) / 1e6
        print(f"{output_path}: {len(entries)} entries, {secs:.1f}s, "
              f"{os.path.getsize(output_path)} bytes, "
              f"{dropped} dropped, {stolen} stolen")

    try:
        remember_output_directory(
            output_destination if output_kind == "dir"
            else os.path.dirname(os.path.abspath(output_destination)))
    except OSError as error:
        print(f"warning: could not remember output directory: {error}",
              file=sys.stderr)


if __name__ == "__main__":
    main()