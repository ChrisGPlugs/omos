#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# SPDX-FileCopyrightText: 2026 OMOS contributors
"""Cross-check: records and Xenium envelopes written by tools/omos_settings.py (the packer's) read back the same in the
manager's C++ decoder, and both refuse the same damaged ones."""
import os
import subprocess
import sys
import tempfile

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "tools"))
import omos_settings  # noqa: E402

binary = sys.argv[1]
cases = [
    dict(sequence=1),
    dict(sequence=7, layout=omos_settings.LAYOUT_UPPER_512, default_slot=8, timeout=12, names={3: "Stock 5838", 8: "Dev kernel"},
         hashes={3: bytes(range(1, 33)), 8: bytes(range(100, 132))}),
    dict(sequence=0xFFFFFFFF, layout=omos_settings.LAYOUT_ONE_MB, default_slot=9, timeout=0, names={9: "X" * 40}),
    dict(sequence=8, timeout=9, names={3: "Net"}, writer="0.2.0", network={"web": True}),
    dict(sequence=9, writer="0.2.0", network={"web": False, "time_server": "time.example.org",
                                              "addresses": ["192.168.1.50", "255.255.255.0", "192.168.1.1", "192.168.1.1", "9.9.9.9"]}),
]
failures = 0
header = open(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "src", "settings", "settings.hpp")).read()
for name in ("UNFINISHED_MARK", "NO_RECORD_MARK", "FOUND_MARK"):
    mark = getattr(omos_settings, name)
    if len(mark) != omos_settings.HASH_BYTES or f'{name}[RECORDED_HASH_BYTES + 1] = "{mark.decode()}"' not in header:
        failures += 1
        print(f"FAIL {name} differs between settings.hpp and omos_settings.py")
with tempfile.TemporaryDirectory() as tmp:
    path = os.path.join(tmp, "record.bin")
    for case in cases:
        record = omos_settings.encode(**case)
        with open(path, "wb") as f:
            f.write(record)
        got = subprocess.run([binary, "--decode", path], capture_output=True, text=True, timeout=30).stdout.strip()
        fields = omos_settings.decode(record)
        want = f"sequence={fields['sequence']} layout={fields['layout']} default={fields['default']} timeout={fields['timeout']}"
        for slot in range(3, 10):
            want += f" name{slot}={fields['names'][slot]}"
            if slot in fields["hashes"]:
                h = fields["hashes"][slot]
                want += f" hash{slot}={h[0]:02x}{h[15]:02x}"
        if fields["network"]:
            n = fields["network"]
            a = n["addresses"] or ["0.0.0.0"] * 5
            want += f" web={int(n['web'])} fixed={int(bool(n['addresses']))} address={a[0]} dns2={a[4]} time={n['time_server']}"
        ok = got == want
        failures += not ok
        print(f"{'PASS' if ok else 'FAIL'} settings record {case.get('sequence')}" + ("" if ok else f"\n  C++:    {got}\n  Python: {want}"))
    bad = bytearray(omos_settings.encode(sequence=3))
    bad[300] = 1  # a reserved byte (a later version's field)
    with open(path, "wb") as f:
        f.write(bad)
    got = subprocess.run([binary, "--decode", path], capture_output=True, text=True, timeout=30).stdout.strip()
    ok = got == "invalid" and omos_settings.decode(bytes(bad)) is None
    failures += not ok
    print(f"{'PASS' if ok else 'FAIL'} both refuse a record with reserved bytes set")
    # Envelopes: the same fields (the generation as the sequence) and flags; the damaged ones refused by both.
    record = omos_settings.encode(sequence=99, layout=1, default_slot=7, timeout=4, names={7: "Env"})
    envelopes = [("generation 5", omos_settings.encode_envelope(record, 5), True),
                 ("generation FFFFFFFF, other slot not OMOS's", omos_settings.encode_envelope(record, 0xFFFFFFFF, False), True),
                 ("not committed", omos_settings.encode_envelope(record, 5, commit=False), False)]
    for at, value, what in ((0x3FFF, 0x10, "torn commit"), (0x50, 0x00, "payload byte"), (0x09, 0x01, "header byte"),
                            (0x3E10, 0x00, "EEPROM area"), (0x3F40, 0x00, "reserved byte"), (0x300, 0x00, "payload padding")):
        bad = bytearray(envelopes[0][1])
        bad[at] = value
        envelopes.append((what, bytes(bad), False))
    for what, env, good in envelopes:
        with open(path, "wb") as f:
            f.write(env)
        got = subprocess.run([binary, "--decode", path], capture_output=True, text=True, timeout=30).stdout.strip()
        fields = omos_settings.decode_envelope(env)
        if good:
            want = (f"sequence={fields['sequence']} layout={fields['layout']} default={fields['default']} timeout={fields['timeout']}"
                    f" flags={fields['flags']}")
            ok = got.startswith(want + " ")
        else:
            ok = got == "invalid" and fields is None
        failures += not ok
        print(f"{'PASS' if ok else 'FAIL'} envelope: {what}" + ("" if ok else f"\n  C++:    {got}\n  Python: {fields}"))
print(f"RESULT: {'FAILED' if failures else 'PASSED'}")
sys.exit(1 if failures else 0)
