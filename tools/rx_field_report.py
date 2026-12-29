#!/usr/bin/env python3
"""Summarize RX field trials without exporting addresses or input contents."""
import argparse
import csv
import re
from pathlib import Path

DRAW = re.compile(r"\[Draw\] ms=(\d+) fresh=(\d+) draws=(\d+) maxGapUs=(\d+) gaps100ms=(\d+)")
PAD = re.compile(r"pad\(id=(\d+) mask=(\d+) changes=(\d+) pressedPkts=(\d+)\)")
PAD_COUNT = re.compile(r"pad\(count=(\d+) id=(\d+) changes=(\d+) pressedPkts=(\d+)\)")
PATH_FIELDS = "media recvTotalUs recvAvgUs recvMaxUs hbPreMs hbSendUs echoes echoMaxMs echoAgeMs nackCalls nackUs".split()
BIND = re.compile(r"\[PadBind\] original=(\d+) disabled=(\d+) attempt=(\d+) accepted=(\d+) current=(\d+)")
AVQ = re.compile(r"avq\(.*? drop=(\d+).*? ovf=(\d+) pskip=(\d+)")
CPU = re.compile(r"\[RX\] cpu/gpu/emcMHz=(\d+)/")
RATE = re.compile(r"\[RTC\] alive .*?rtt=(-?\d+)ms .*?kbps=(\d+)")
SRTP = re.compile(r"\[Srtp\] ok=(\d+) fail=(\d+) rtcpOk=(\d+) rtcpFail=(\d+) resets=(\d+) resetEn=(\d+)(.*)")
FIELDS = ("session time kind ms fresh draws fresh_fps max_gap_us gaps100ms original disabled "
          "attempt accepted id mask changes pressed_pkts drop ovf pskip cpu rtt_ms kbps count gpu emc "
          "srtp_ok srtp_fail srtcp_ok srtcp_fail srtp_resets srtp_reset_en srtp_errs").split() + PATH_FIELDS


def events(lines):
    """Keep independent probe timestamps. Perf counters are cumulative per session."""
    session = 0
    for line in lines:
        if "[Session] launch start" in line:
            session += 1
        stamp = re.match(r"^\d{1,2}:\d\d:\d\d\.\d{3}", line)
        if not stamp:
            continue
        row = dict(session=session, time=stamp.group())
        if m := DRAW.search(line):
            ms, fresh, draws, gap, stalls = map(int, m.groups())
            if ms:
                yield dict(row, kind="draw", ms=ms, fresh=fresh, draws=draws,
                           fresh_fps=round(1000*fresh/ms, 2), max_gap_us=gap, gaps100ms=stalls)
        elif m := BIND.search(line):
            yield dict(row, kind="bind", **dict(zip(("original", "disabled", "attempt", "accepted", "id"), m.groups())))
        elif "[RttPath]" in line:
            fields = dict(re.findall(r"(\w+)=(-?\d+)", line))
            row.update({k: fields[k] for k in PATH_FIELDS if k in fields})
            if clock := re.search(r"MHz=(\d+)/(\d+)/(\d+)", line):
                row.update(zip(("cpu", "gpu", "emc"), clock.groups()))
            yield dict(row, kind="path")
        elif m := AVQ.search(line):
            row.update(zip(("drop", "ovf", "pskip"), m.groups()))
            if pad := PAD.search(line):
                row.update(zip(("id", "mask", "changes", "pressed_pkts"), pad.groups()))
            elif pad := PAD_COUNT.search(line):
                row.update(zip(("count", "id", "changes", "pressed_pkts"), pad.groups()))
            yield dict(row, kind="perf")
        elif m := CPU.search(line):
            yield dict(row, kind="cpu", cpu=m[1])
        elif m := RATE.search(line):
            yield dict(row, kind="rtc", rtt_ms=m[1], kbps=m[2])
        elif m := SRTP.search(line):
            yield dict(row, kind="srtp", srtp_ok=m[1], srtp_fail=m[2], srtcp_ok=m[3],
                       srtcp_fail=m[4], srtp_resets=m[5], srtp_reset_en=m[6],
                       srtp_errs=m[7].strip())
        elif "[Video] reference broken" in line:
            yield dict(row, kind="broken")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("log", type=Path)
    parser.add_argument("--csv", type=Path, required=True)
    args = parser.parse_args()
    with args.log.open(encoding="utf-8", errors="replace") as src:
        rows = list(events(src))
    with args.csv.open("x", encoding="utf-8", newline="") as dest:
        writer = csv.DictWriter(dest, fieldnames=FIELDS)
        writer.writeheader()
        writer.writerows(rows)
    for session in sorted({r["session"] for r in rows}):
        group = [r for r in rows if r["session"] == session]
        draws = [r for r in group if r["kind"] == "draw"]
        print(f"session={session} draw_windows={len(draws)} broken={sum(r['kind']=='broken' for r in group)}")
        if draws:
            fps = 1000 * sum(r["fresh"] for r in draws) / sum(r["ms"] for r in draws)
            print(f"fresh_draw_fps={fps:.2f} max_gap_us={max(r['max_gap_us'] for r in draws)}")


if __name__ == "__main__":
    main()
