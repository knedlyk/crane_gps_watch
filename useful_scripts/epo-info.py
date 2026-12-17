#!/usr/bin/env python3

import sys
from pathlib import Path
from datetime import datetime, timedelta, timezone

GPS_EPOCH = datetime(1980, 1, 6, tzinfo=timezone.utc)

def detect(data, record_size):
    set_size = 32 * record_size
    timestamps = []
    offset = 0

    while offset + set_size <= len(data):
        block = data[offset:offset + set_size]

        if all(b == 0xff for b in block):
            break

        hours = int.from_bytes(block[:3], "little")

        for sat in range(32):
            pos = sat * record_size
            record = block[pos:pos + record_size]

            if record[:3] != block[:3]:
                return None

            if record[3] not in (0, sat + 1):
                return None

        if timestamps and hours != timestamps[-1] + 6:
            return None

        timestamps.append(hours)
        offset += set_size

    if not timestamps:
        return None

    padding = data[offset:]

    if any(b != 0xff for b in padding):
        return None

    return timestamps, offset, len(padding)


data = Path(sys.argv[1]).read_bytes()

for name, record_size in [("EPO-I", 60), ("EPO-II", 72)]:
    result = detect(data, record_size)

    if result is None:
        continue

    timestamps, used, padding = result

    start = GPS_EPOCH + timedelta(hours=timestamps[0])
    expiry = GPS_EPOCH + timedelta(hours=timestamps[-1] + 6)

    print(f"File:            {sys.argv[1]}")
    print(f"Format:          {name}")
    print(f"File size:       {len(data)} bytes")
    print(f"Record size:     {record_size} bytes")
    print(f"Set size:        {record_size * 32} bytes")
    print(f"Complete sets:   {len(timestamps)}")
    print(f"Records:         {len(timestamps) * 32}")
    print(f"Prediction data: {used} bytes")
    print(f"Padding:         {padding} bytes")
    print(f"Valid from:      {start}")
    print(f"Expires:         {expiry}")
    print(f"Coverage:        {expiry - start}")
    break
else:
    sys.exit("Unknown or invalid EPO format")