#!/usr/bin/env python3
"""Experimental offline MediaTek GPS EPO-II (72 bytes) to EPO-I (60 bytes).

Reverse-engineered from two EPO-I and two EPO-II samples; satellite positions
and clock coefficients compared with independent BKG RINEX 3 navigation data.
Receiver acceptance and discarded EPO-II health/quality metadata are untested.
V2 supports the checksum-valid unavailable-satellite placeholder (SVID 0).
This program never connects to a receiver or writes flash.
"""
import argparse
import collections
import datetime as dt
import functools
import gzip
import math
import operator
import pathlib
import statistics
import struct
import sys

EPOCH = dt.datetime(1980, 1, 6)
SATELLITES = 32
HOURS_PER_SET = 6
XOR_BASE = 0x070E31C6
GPS_WEEK_SECONDS = 604800
GPS_OMEGA = 7.2921151467e-5
GPS_MU = 3.986005e14


def hour(w):
    return w[0] & 0xFFFFFF


def svid(w):
    return w[0] >> 24


def gps_date(h):
    return (EPOCH + dt.timedelta(hours=h)).isoformat(" ") + " GPS"


def xor_checksum(words):
    return functools.reduce(operator.xor, words, 0)


def signed(v, bits):
    v &= (1 << bits) - 1
    return v - (1 << bits) if v & (1 << (bits - 1)) else v


def parse_sets(data, size):
    length = size * SATELLITES
    nwords = size // 4
    records = []
    pos = 0
    start = None
    while pos < len(data):
        if data[pos:pos + length] == b"\xff" * min(length, len(data) - pos):
            if all(x == 255 for x in data[pos:]):
                break
        if pos + length > len(data):
            raise ValueError("truncated satellite set or invalid padding")
        group = list(struct.iter_unpack("<" + "I" * nwords, data[pos:pos + length]))
        h = hour(group[0])
        if start is None:
            start = h
            if h % 6 or not 200000 <= h <= 1500000:
                raise ValueError("implausible first GPS hour")
        if h != start + 6 * (len(records) // 32):
            raise ValueError("non-consecutive GPS epochs")
        for prn, w in enumerate(group, 1):
            # Both formats can mark an unavailable satellite with SVID 0.
            # Preserve the physical slot; never renumber it into a valid PRN.
            if hour(w) != h or svid(w) not in (0, prn):
                raise ValueError(f"unexpected satellite or hour at set {len(records)//32}, PRN {prn}")
        records.extend(group)
        pos += length
    if not records:
        raise ValueError("empty EPO data")
    return records, len(data) - pos


def check_legacy(w):
    h = hour(w)
    tow16 = (h % 168) * 225
    if (w[1] >> 14 or w[2] >> 16 != tow16 or w[5] >> 16 != tow16
        or w[7] & 0xFFC00000 != 0x80000000
        or w[8] >> 16 != ((h % 168 + 1) << 8) | 0xFF):
        raise ValueError(f"legacy layout check failed at GPS hour {h}, SVID {svid(w)}")


def convert_unavailable(w):
    """Recognize the EPO-II empty-SVID variant; do not fabricate an orbit.

    Observed in the 2026-12-17 sample at slot 27. The zero-SVID mask is
    XOR_BASE itself, NOT the mask for the physical slot. Require the
    observed unavailable flag and zero orbital/clock data after decoding.
    Preserve SVID 0 and emit only EPO-I structural time fields.
    """
    h = hour(w)
    decoded = [w[j] ^ XOR_BASE for j in range(2, 14)]
    if (svid(w) != 0 or w[15] != 0x5000001C
        or w[1] & 0xFFFF or w[14] != 0
        or any(decoded[j-2] for j in (2, 3, 4, 5, 6, 9, 10, 11, 12, 13))
        or decoded[7-2] & 0x003FFFFF
        or decoded[8-2] & 0x00FFFFFF):
        raise ValueError(f"unrecognized unavailable EPO-II record at GPS hour {h}")
    out = [0] * 15
    out[0] = h  # SVID intentionally remains 0 (unavailable).
    out[2] = out[5] = ((h % 168) * 225) << 16
    out[7] = 0x80000000
    out[8] = ((h % 168 + 1) << 24) | 0x00FF0000
    check_legacy(out)
    return tuple(out)


def convert_record(w):
    if len(w) != 18:
        raise ValueError("expected an 18-word EPO-II record")
    h, prn = hour(w), svid(w)
    if xor_checksum(w[:17]) != w[17]:
        raise ValueError(f"EPO-II checksum failure at GPS hour {h}, PRN {prn}")
    if prn == 0:
        return convert_unavailable(w)
    if not 1 <= prn <= 32 or w[1] & 0xC000:
        raise ValueError(f"unsupported SVID or word 1 flags at GPS hour {h}, PRN {prn}")
    if w[15] != 0x1000001C:
        raise ValueError(f"unrecognized EPO-II word 15: 0x{w[15]:08x}")
    mask = XOR_BASE ^ (prn << 12)
    out = list(w[:15])
    # Word 0: GPS hour/SVID, unchanged. Word 1: retain inclination rate.
    out[1] &= 0x3FFF
    # Words 2..13, with special treatment of new metadata in 7/8.
    for j in range(2, 14):
        out[j] ^= mask
    if (out[8] >> 16) & 255 != 255:
        raise ValueError(f"unexpected decoded word 8 at GPS hour {h}, PRN {prn}")
    out[7] = 0x80000000 | (out[7] & 0x003FFFFF)
    out[8] = ((h % 168 + 1) << 24) | 0x00FF0000 | (out[8] & 0xFFFF)
    # Word 14 is NOT XORed. This exception is verified by orbit propagation.
    # Words 15..17 are absent from EPO-I; the full checksum was checked above.
    check_legacy(out)
    return tuple(out)


def detect(data):
    matches = []
    errors = []
    for size in (60, 72):
        try:
            records, pad = parse_sets(data, size)
            matches.append((size, records, pad))
        except ValueError as exc:
            errors.append(f"{size}-byte records: {exc}")
    if not matches:
        raise ValueError("not a recognized GPS-only EPO-I/EPO-II file (" + "; ".join(errors) + ")")
    if len(matches) != 1:
        raise ValueError("ambiguous EPO format: both 60- and 72-byte layouts matched")
    return matches[0]


def save_legacy(path, records):
    for w in records:
        check_legacy(w)
    payload = b"".join(struct.pack("<15I", *w) for w in records)
    parsed, padding = parse_sets(payload, 60)
    if parsed != records or padding:
        raise ValueError("internal round-trip check failed")
    # Exclusive create prevents accidental overwriting of original EPO files.
    with path.open("xb") as f:
        f.write(payload)
    print(f"Output:     {path} ({len(payload)} bytes)")


def epo_parameters(w):
    h = hour(w)
    angle = math.pi * 2**-31
    rate = math.pi * 2**-43
    return dict(
        ts=h * 3600, week=h // 168, toe=(h % 168) * 3600,
        af0=signed(w[7], 22) * 2**-31, af1=signed(w[2], 16) * 2**-43, af2=0,
        idot=signed(w[1], 14) * rate, dn=signed(w[3], 16) * rate,
        Crs=signed(w[3] >> 16, 16) * 2**-5,
        Cuc=signed(w[4] >> 16, 16) * 2**-29, Cus=signed(w[4], 16) * 2**-29,
        Cis=signed(w[5], 16) * 2**-29,
        Crc=signed(w[6], 16) * 2**-5, Cic=signed(w[6] >> 16, 16) * 2**-29,
        ODot=signed(w[8], 16) * rate, M0=signed(w[9], 32) * angle,
        e=w[10] * 2**-33, sqrtA=w[11] * 2**-19, O0=signed(w[12], 32) * angle,
        i0=signed(w[13], 32) * angle, omega=signed(w[14], 32) * angle
    )


def orbit(d, t):
    """Standard GPS broadcast orbit, ECEF metres (no signal transit correction)."""
    toe = d["toe"]
    tk = t - (d["week"] * GPS_WEEK_SECONDS + toe)
    a, e = d["sqrtA"]**2, d["e"]
    if not 0 <= e < 1 or a <= 0:
        raise ValueError("invalid orbital parameters")
    M = d["M0"] + (math.sqrt(GPS_MU / a**3) + d["dn"]) * tk
    E = M
    for _ in range(12):
        E = M + e * math.sin(E)
    phi = math.atan2(math.sqrt(1-e*e) * math.sin(E), math.cos(E)-e) + d["omega"]
    ss, cc = math.sin(2*phi), math.cos(2*phi)
    u = phi + d["Cus"]*ss + d["Cuc"]*cc
    r = a*(1-e*math.cos(E)) + d["Crs"]*ss + d["Crc"]*cc
    inc = d["i0"] + d["idot"]*tk + d["Cis"]*ss + d["Cic"]*cc
    O = d["O0"] + (d["ODot"] - GPS_OMEGA)*tk - GPS_OMEGA*toe
    x, y = r*math.cos(u), r*math.sin(u)
    return (x*math.cos(O)-y*math.cos(inc)*math.sin(O),
            x*math.sin(O)+y*math.cos(inc)*math.cos(O),
            y*math.sin(inc))


def read_rinex(path):
    """Read GPS LNAV records in RINEX 3 mixed or GPS-only navigation files."""
    opener = gzip.open if path.suffix == ".gz" else open
    with opener(path, "rt", encoding="ascii", errors="replace") as f:
        lines = f.read().splitlines()
    if not lines or not lines[0][:9].strip().startswith("3."):
        raise ValueError(f"{path}: expected RINEX 3 navigation data")
    start = next((i+1 for i,l in enumerate(lines) if "END OF HEADER" in l), None)
    if start is None:
        raise ValueError(f"{path}: incomplete RINEX header")
    names = ("af0 af1 af2 IODE Crs dn M0 Cuc e Cus sqrtA toe Cic O0 Cis i0 Crc "
             "omega ODot idot codes week L2P accuracy health tgd iodc transmission fit").split()
    def fnum(v):
        return float(v.replace("D","E").replace("d","e")) if v.strip() else math.nan
    nav = []
    for i in range(start,len(lines)):
        l = lines[i]
        if not (l.startswith("G") and l[1:3].isdigit()):
            continue
        if i+7 >= len(lines):
            raise ValueError(f"{path}: truncated GPS record")
        stamp = dt.datetime(*map(int,l[3:23].split()))
        values = [fnum(l[j:j+19]) for j in (23,42,61)]
        for row in lines[i+1:i+8]:
            values.extend(fnum(row[j:j+19]) for j in (4,23,42,61))
        d = dict(zip(names,values))
        d.update(prn=int(l[1:3]), ts=(stamp-EPOCH).total_seconds())
        nav.append(d)
    return nav


def validate_orbits(records, paths):
    nav = collections.defaultdict(list)
    for path in paths:
        for d in read_rinex(path):
            nav[d["prn"]].append(d)
    # Use the same selection rule for old and converted records:
    # nearest broadcast time of clock, within three hours, healthy.
    poserrs, drift, clock = [], [], []
    for w in records:
        prn,t = svid(w),hour(w)*3600
        if prn == 0 or not nav[prn]:
            continue
        d = min(nav[prn],key=lambda d:abs(d["ts"]-t))
        if abs(d["ts"]-t)>10800 or d["health"]!=0:
            continue
        p = epo_parameters(w)
        poserrs.append(math.dist(orbit(p,t),orbit(d,t)))
        delta=t-d["ts"]
        drift.append(abs(signed(w[2],16)-round((d["af1"]+2*delta*d["af2"])/2**-43)))
        clock.append(abs(p["af0"]-(d["af0"]+delta*d["af1"]+delta**2*d["af2"]))*1e9)
    print(f"RINEX matches: {len(poserrs)} healthy records with reference within 3 hours")
    if poserrs:
        print(f"Orbit difference: median {statistics.median(poserrs):.3f} m, mean {statistics.mean(poserrs):.3f} m, max {max(poserrs):.3f} m")
        print(f"Clock drift: {sum(v==0 for v in drift)}/{len(drift)} exact, {sum(v<=1 for v in drift)}/{len(drift)} within 1 quantization unit")
        print(f"Clock offset: median absolute difference {statistics.median(clock):.3f} ns")
    else:
        print("No matching reference epochs; orbital validation not performed.")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("input",type=pathlib.Path)
    parser.add_argument("output",nargs="?",type=pathlib.Path,help="new legacy EPO file; omit with --check")
    sel = parser.add_mutually_exclusive_group()
    sel.add_argument("--start-set",type=int,help="first zero-based six-hour set (default 0)")
    sel.add_argument("--start-date",help="first GPS-calendar date at 00:00 (YYYY-MM-DD, or today)")
    parser.add_argument("--sets",type=int,default=None,help="number of six-hour sets (default 28 for conversion, all for --check)")
    parser.add_argument("--check",action="store_true",help="validate without writing; accepts EPO-I or EPO-II")
    parser.add_argument("--rinex",nargs="+",type=pathlib.Path,help="optional matching RINEX 3 navigation files, compressed or plain")
    args = parser.parse_args()
    if args.check and args.output is not None:
        parser.error("--check does not write output")
    if not args.check and args.output is None:
        parser.error("output required for conversion")
    try:
        size, records, pad = detect(args.input.read_bytes())
        if size == 60:
            if not args.check:
                raise ValueError("input already uses EPO-I format; use --check")
            for w in records:
                check_legacy(w)
            legacy = records
        else:
            # Validate/decode every source record, including unused sets.
            legacy = [convert_record(w) for w in records]
        total = len(records)//32
        first = args.start_set if args.start_set is not None else 0
        if args.start_date:
            if args.start_date=="today":
                # GPS-UTC was +18 seconds in both sample eras. This is only
                # a date-selection convenience, not used to rewrite epochs.
                date=(dt.datetime.now(dt.timezone.utc)+dt.timedelta(seconds=18)).date()
            else:
                date=dt.date.fromisoformat(args.start_date)
            target=(dt.datetime.combine(date,dt.time())-EPOCH).total_seconds()//3600
            delta=int(target)-hour(records[0])
            if delta%6:
                raise ValueError("requested date not on file's six-hour grid")
            first=delta//6
        count=args.sets if args.sets is not None else (total-first if args.check else 28)
        if first<0 or count<=0 or first+count>total:
            raise ValueError(f"requested sets {first}..{first+count-1} outside input 0..{total-1}")
        chosen=legacy[first*32:(first+count)*32]
        print(f"Input:      {args.input}")
        print(f"Format:     EPO-{'II' if size==72 else 'I'}; {total} sets; {pad} FF padding bytes")
        if size==72:
            print(f"Checksum:   all {len(records)} EPO-II records verified")
        print(f"Selection:  sets {first}..{first+count-1} ({count} sets, {len(chosen)} records)")
        print(f"GPS start:  {gps_date(hour(chosen[0]))}")
        print(f"GPS end:    {gps_date(hour(chosen[-1])+6)}")
        unavailable = collections.Counter(i % SATELLITES + 1
                                          for i, w in enumerate(chosen) if svid(w) == 0)
        if unavailable:
            print(f"Unavailable satellites: {sum(unavailable.values())} records preserved as SVID 0")
            print("Unavailable slots: " + ", ".join(f"{slot} ({n} sets)"
                                                   for slot, n in sorted(unavailable.items())))
        print("Legacy record structure: passed")
        if args.rinex:
            validate_orbits(chosen,args.rinex)
        if not args.check:
            save_legacy(args.output,chosen)
        print("Experimental: watch firmware acceptance and EPO-II quality/health metadata unverified.")
        return 0
    except (OSError,ValueError,OverflowError) as e:
        print(f"Error: {e}",file=sys.stderr)
        return 1


if __name__=="__main__":
    sys.exit(main())
