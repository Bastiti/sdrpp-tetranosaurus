#!/usr/bin/env python3
"""End-to-end decoder tests on signals synthesised by libtetra's generators.

TMO: tetra_tmo_gen builds a cell with clear speech on one timeslot from a speech file we write,
     so the decoded speech frames must come back bit-exact and in order.
ACELP: speech-like audio is encoded with the ETSI reference encoder; the in-house decoder must match the
       reference decoder bit for bit, on clean speech, on random/bad frames, and after the whole RF chain.
DMO: tetra_gen plays libtetra's reference scenario (group call, stolen slot, TX ceased,
     reservation, status SDS, fragmented SDS-TL text) with a frequency offset and noise.
"""
import argparse
import filecmp
import math
import os
import random
import re
import struct
import subprocess
import sys

FRAME_WORDS = 138  # BFI + 137 bits, int16 each (ETSI serial format)


def run(cmd):
    p = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    if p.returncode != 0:
        print(p.stdout)
        raise RuntimeError(f"command failed: {' '.join(cmd)}")
    return p.stdout


def read_ser(path):
    data = open(path, 'rb').read()
    n = len(data) // (FRAME_WORDS * 2)
    return [struct.unpack(f'<{FRAME_WORDS}h', data[i * FRAME_WORDS * 2:(i + 1) * FRAME_WORDS * 2]) for i in range(n)]


def crc(out, name):
    m = re.search(rf'^{re.escape(name)}\s+ok (\d+) fail (\d+)', out, re.M)
    return (int(m.group(1)), int(m.group(2))) if m else (0, 0)


class Suite:
    def __init__(self):
        self.failed = 0
        self.passed = 0

    def check(self, cond, what):
        if cond:
            self.passed += 1
            print(f'  ok    {what}')
        else:
            self.failed += 1
            print(f'  FAIL  {what}')


def tmo_case(s, a, name, tn, cell, offset, audio=None, expect_audio_ts=None, multiframes=10):
    print(f'TMO: {name}')
    w = a.work
    known = os.path.join(w, f'{name}.known.ser')
    rnd = random.Random(name)
    frames = []
    with open(known, 'wb') as f:
        for _ in range(150):
            bits = [rnd.getrandbits(1) for _ in range(137)]
            frames.append(tuple(bits))
            f.write(struct.pack('<h', 0) + struct.pack('<137h', *bits))
    iq = os.path.join(w, f'{name}.cs16')
    run([os.path.join(a.gen, 'tetra_tmo_gen'), '-n', str(multiframes), '-t', str(tn), '-c', cell, '-r', '288000', '-s', known, iq])
    dec = os.path.join(w, f'{name}.dec.ser')
    cmd = [a.cli, '--speech-out', dec]
    if audio is not None:
        cmd += ['--audio', str(audio)]
    out = run(cmd + [iq, 'cs16', '288000', str(offset)])

    mcc, mnc, cc = cell.split(':')
    s.check(f'cell: MCC {mcc} MNC {mnc} CC {cc}' in out, f'cell {mcc}/{mnc} colour code {cc}')
    for ch in ('BSCH', 'SCH/HD'):
        ok, bad = crc(out, ch)
        s.check(ok > 0 and bad == 0, f'{ch} {ok} ok, {bad} CRC errors')
    ok, bad = crc(out, 'TCH/S')
    s.check(bad == 0 and ok >= 17 * (multiframes - 1), f'TCH/S {ok} ok, {bad} CRC errors')
    m = re.search(r'speech slots per TS: (\d+) (\d+) (\d+) (\d+), audio from TS(\d+)', out)
    per_ts = [int(x) for x in m.groups()[:4]]
    s.check(per_ts[tn - 1] == ok and sum(per_ts) == ok, f'speech only on TS{tn} ({per_ts})')
    if expect_audio_ts is not None:
        s.check(int(m.group(5)) == expect_audio_ts, f'audio selector on TS{expect_audio_ts} (got TS{m.group(5)})')

    index = {f: i for i, f in enumerate(frames)}
    got = [index.get(tuple(f[1:]), -1) for f in read_ser(dec)]
    exact = sum(1 for g in got if g >= 0)
    seq = [g for g in got if g >= 0]
    in_order = all((b - a_) % len(frames) == 1 for a_, b in zip(seq, seq[1:]))
    s.check(len(got) > 0 and exact == len(got), f'speech frames bit-exact: {exact}/{len(got)}')
    s.check(in_order, 'speech frames in order')


def tch_pattern(seed):
    # libtetra tools/dmo_scenario.c scn_tch_pattern(): xorshift32 bits used as DMO traffic payload
    r = (0x9e3779b9 ^ (seed * 2654435761)) & 0xffffffff
    out = []
    for _ in range(432):
        r ^= (r << 13) & 0xffffffff
        r ^= r >> 17
        r ^= (r << 5) & 0xffffffff
        out.append(r & 1)
    return out


def dmo_case(s, a, name, snr, offset, strict=True):
    print(f'DMO: {name}')
    iq = os.path.join(a.work, f'{name}.cf32')
    gen = run([os.path.join(a.gen, 'tetra_gen'), '-o', 'cf32', '-r', '288000', '-f', str(offset), '-s', str(snr), iq])
    m = re.search(r'(\d+) traffic slots', gen)
    expected_traffic = int(m.group(1)) if m else 0
    traffic = os.path.join(a.work, f'{name}.traffic.txt')
    out = run([a.cli, '--dmo', '--traffic-out', traffic, iq, 'cf32', '288000', '0'])

    s.check('DM-SETUP: DMO group call from 2002 to 1001' in out, 'DM-SETUP group call 2002 -> 1001')
    s.check('DM-SDS UDATA status from 3003 to 2002: 32771' in out, 'status SDS 32771 from 3003')
    s.check('Text from 3003 to 2002: Hello from libtetra! This DMO text spans SCH/F fragments.' in out, 'fragmented SDS-TL text')
    if strict:
        s.check('DM-TX CEASED by 2002' in out, 'DM-TX CEASED')
        s.check('DM-RESERVED' in out, 'DM-RESERVED')
        for ch in ('BSCH', 'SCH/F'):
            ok, bad = crc(out, ch)
            s.check(ok > 0 and bad == 0, f'{ch} {ok} ok, {bad} CRC errors')
    lines = open(traffic).read().split('\n')
    exact = sum(1 for l in lines if l and [int(c) for c in l.split()[2]] == tch_pattern(int(l.split()[1])))
    need = expected_traffic - 1 if strict else expected_traffic // 2  # one slot has a stolen half
    s.check(exact >= need, f'traffic slots bit-exact: {exact} (generator sent {expected_traffic})')


def synth_speech(path, seconds=8):
    """Speech-like test audio: pulse train through moving formants, with silence, noise and an overloaded part."""
    rnd = random.Random(5)
    fs, out, phase = 8000, [], 0.0
    state = [[0.0, 0.0] for _ in range(3)]
    vowels = [(730, 1090, 2440), (270, 2290, 3010), (300, 870, 2240), (530, 1840, 2480), (640, 1190, 2390)]
    for seg in range(seconds * 4):
        kind = seg % 8
        amp = [0.0, 1.0, 0.6, 1.0, 0.05, 1.0, 3.0, 1.0][kind]
        formants = vowels[seg % 5]
        f0 = 90 + 60 * math.sin(seg) + (80 if seg % 3 == 0 else 0)
        n = fs // 4
        for i in range(n):
            phase += f0 * (1 + 0.1 * math.sin(2 * math.pi * i / n)) / fs
            if kind == 4:
                x = rnd.gauss(0, 1)
            else:
                x = 1.0 if phase >= 1 else 0.0
                if phase >= 1:
                    phase -= 1
            y = x
            for k, (f, bw) in enumerate(zip(formants, (80, 120, 160))):
                r = math.exp(-math.pi * bw / fs)
                v = y + 2 * r * math.cos(2 * math.pi * f / fs) * state[k][0] - r * r * state[k][1]
                state[k][1], state[k][0] = state[k][0], v
                y = v
            out.append(max(-32768, min(32767, int(y * amp * 900))))
    with open(path, 'wb') as f:
        f.write(struct.pack(f'<{len(out)}h', *out))


def acelp_cases(s, a):
    print('ACELP: in-house decoder against the ETSI reference')
    w = a.work
    speech, ser = os.path.join(w, 'speech.raw'), os.path.join(w, 'speech.ser')
    synth_speech(speech)
    run([os.path.join(a.etsi, 'scoder'), speech, ser, os.path.join(w, 'speech.syn')])

    def compare(ser_in, label):
        ref, mine = os.path.join(w, 'ref.pcm'), os.path.join(w, 'mine.pcm')
        run([os.path.join(a.etsi, 'sdecoder'), ser_in, ref])
        run([a.acelp, ser_in, mine])
        same = os.path.getsize(ref) == os.path.getsize(mine) and os.path.getsize(ref) > 0 and filecmp.cmp(ref, mine, shallow=False)
        s.check(same, f'{label}: bit-exact with the reference decoder ({os.path.getsize(ref) // 480} frames)')

    compare(ser, 'encoded speech')

    rnd = random.Random(11)
    frames = [open(ser, 'rb').read()[i:i + 276] for i in range(0, os.path.getsize(ser), 276)]
    stress = []
    for _ in range(2000):
        r = rnd.random()
        if r < 0.5:
            bits = [rnd.getrandbits(1) for _ in range(137)]
            stress.append(struct.pack('<h', 1 if rnd.random() < 0.15 else 0) + struct.pack('<137h', *bits))
        elif r < 0.8:
            f = bytearray(rnd.choice(frames))
            if rnd.random() < 0.2:
                f[0:2] = struct.pack('<h', 1)
            stress.append(bytes(f))
        elif r < 0.9:
            stress += [struct.pack('<h', 1) + struct.pack('<137h', *([0] * 137))] * rnd.randint(2, 8)
        else:
            stress.append(struct.pack('<h', 0) + struct.pack('<137h', *([rnd.getrandbits(1)] * 137)))
    stress_ser = os.path.join(w, 'stress.ser')
    open(stress_ser, 'wb').write(b''.join(stress))
    compare(stress_ser, 'random and bad frames')

    # Whole chain: speech over a synthetic TMO carrier, decoded to audio by tetra_cli
    iq, rx_ser, wav = os.path.join(w, 'speech_rf.cs16'), os.path.join(w, 'rx.ser'), os.path.join(w, 'rx.wav')
    run([os.path.join(a.gen, 'tetra_tmo_gen'), '-n', '10', '-t', '2', '-r', '288000', '-s', ser, iq])
    run([a.cli, '--quiet', '--speech-out', rx_ser, iq, 'cs16', '288000', '700', wav])
    ref = os.path.join(w, 'rx_ref.pcm')
    run([os.path.join(a.etsi, 'sdecoder'), rx_ser, ref])
    mine = open(wav, 'rb').read()[44:]
    s.check(len(mine) > 0 and mine == open(ref, 'rb').read(), f'RF to audio: bit-exact ({len(mine) // 2 / 8000:.1f} s of speech)')


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--gen', required=True, help='directory holding tetra_gen and tetra_tmo_gen')
    ap.add_argument('--cli', required=True)
    ap.add_argument('--work', required=True)
    ap.add_argument('--acelp', help='acelp_decode test binary')
    ap.add_argument('--etsi', help='directory with the ETSI reference scoder and sdecoder')
    a = ap.parse_args()
    os.makedirs(a.work, exist_ok=True)

    s = Suite()
    tmo_case(s, a, 'tmo_ts3', 3, '901:9999:1', 0, expect_audio_ts=3)
    tmo_case(s, a, 'tmo_ts1_offset', 1, '204:1337:7', 1800, expect_audio_ts=1)
    tmo_case(s, a, 'tmo_fixed_ts2', 4, '206:16:12', -1200, audio=2, expect_audio_ts=2)
    dmo_case(s, a, 'dmo_clean', 30, 0)
    dmo_case(s, a, 'dmo_offset', 25, 1500)
    dmo_case(s, a, 'dmo_weak', 14, -2000, strict=False)
    if a.etsi and a.acelp:
        acelp_cases(s, a)
    else:
        print('ACELP: SKIPPED (ETSI reference codec not available)')

    print(f'\n{s.passed} passed, {s.failed} failed')
    sys.exit(1 if s.failed else 0)


if __name__ == '__main__':
    main()
