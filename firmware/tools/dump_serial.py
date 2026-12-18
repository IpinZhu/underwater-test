"""Read a stopped recorder through a 3.3-V USB-UART adapter (requires pyserial)."""
import argparse
import re
import time
from pathlib import Path

def line_until(port, prefix, timeout):
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        line = port.readline()
        if line.startswith(prefix):
            return line.strip()
        if line.startswith(b"ERR"):
            raise RuntimeError(line.decode(errors="replace"))
    raise TimeoutError(f"No {prefix!r} response; is firmware ready and UART correctly connected?")

def list_sessions(port, timeout):
    port.write(b"sessions\n")
    header = line_until(port, b"UWSESSIONS ", timeout).decode(errors="replace")
    m = re.match(r"^UWSESSIONS 1 count=(\d+) truncated=([01])$", header)
    if not m:
        raise RuntimeError(f"Unexpected sessions header: {header}")
    count = int(m.group(1))
    truncated = m.group(2) == "1"
    sessions = []
    for _ in range(count):
        row = line_until(port, b"UWSESSION ", timeout).decode(errors="replace")
        fields = dict(part.split("=", 1) for part in row.split()[1:] if "=" in part)
        sessions.append({
            "id": int(fields["id"]),
            "start": int(fields["start"]),
            "end": int(fields["end"]),
            "records": int(fields["records"]),
            "complete": fields["complete"] == "1",
            "utc_valid": fields["utc_valid"] == "1",
            "utc_ms": int(fields["utc_ms"]),
        })
    end_line = line_until(port, b"UWSESSIONS END", timeout)
    if end_line != b"UWSESSIONS END":
        raise RuntimeError(f"Unexpected sessions trailer: {end_line!r}")
    return sessions, truncated

def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("port", help="e.g. COM5")
    ap.add_argument("output", type=Path, nargs="?")
    ap.add_argument("--baud", type=int, default=115200)
    ap.add_argument("--address", type=lambda v: int(v, 0), default=0)
    ap.add_argument("--length", type=lambda v: int(v, 0))
    ap.add_argument("--sessions", action="store_true", help="List recorded sessions on device and exit.")
    ap.add_argument("--session", type=int, help="Download only the specified session ID.")
    ap.add_argument("--clear-yes", action="store_true", help="Clear recorded logs on device (preserves saved config).")
    ap.add_argument("--timeout", type=float, default=60)
    args = ap.parse_args()
    try:
        import serial
    except ImportError as exc:
        raise SystemExit("Install optional dependency: python -m pip install pyserial") from exc
    if not args.sessions and not args.clear_yes:
        if args.output is None:
            raise SystemExit("Specify output path, or use --sessions / --clear-yes.")
        if args.output.exists():
            raise SystemExit("Output exists; choose a new filename to preserve previous experiments.")
    port = serial.Serial(port=None, baudrate=args.baud, timeout=1)
    port.dtr = False
    port.rts = False
    port.port = args.port
    with port:
        port.write(b"status\n")
        status = line_until(port, b"state=", args.timeout)
        if b"state=idle " not in status:
            raise SystemExit("Recorder is busy. Send stop and wait for STOPPED before exporting.")
        if args.sessions:
            sessions, truncated = list_sessions(port, args.timeout)
            for idx, item in enumerate(sessions, 1):
                size = item["end"] - item["start"]
                utc = item["utc_ms"] if item["utc_valid"] else "none"
                print(
                    f"#{idx} session={item['id']} range=0x{item['start']:x}..0x{item['end']:x} "
                    f"bytes={size} records={item['records']} complete={int(item['complete'])} utc_ms={utc}"
                )
            if not sessions:
                print("No indexed sessions on device.")
            if truncated:
                print("Warning: session index truncated at firmware limit.")
            return
        if args.clear_yes:
            port.write(b"clear YES\n")
            ack = line_until(port, b"UWCLEAR ", args.timeout).decode(errors="replace")
            m = re.match(r"^UWCLEAR 1 bytes=(\d+)$", ack)
            if not m:
                raise RuntimeError(f"Unexpected clear response: {ack}")
            total = int(m.group(1))
            if total > 0:
                deadline = time.monotonic() + max(args.timeout, 300)
                while time.monotonic() < deadline:
                    port.write(b"status\n")
                    st = line_until(port, b"state=", args.timeout)
                    if b"state=idle " in st:
                        if b"end=0 " not in st or b"error=0" not in st:
                            raise RuntimeError(f"Clear did not complete cleanly: {st.decode(errors='replace')}")
                        break
                    time.sleep(0.25)
                else:
                    raise TimeoutError("Timed out waiting for log clear to complete.")
            print(f"Cleared {total} bytes of recorded logs (saved configuration preserved).")
            return
        end = int(re.search(rb"\bend=(\d+)", status).group(1))
        address = args.address
        length = args.length if args.length is not None else end - address
        if args.session is not None:
            sessions, _ = list_sessions(port, args.timeout)
            match = next((item for item in sessions if item["id"] == args.session), None)
            if match is None:
                raise SystemExit(f"Session {args.session} not found on device.")
            address = match["start"]
            length = match["end"] - match["start"]
        if address < 0 or length <= 0 or address + length > 32 * 1024 * 1024 - 4096:
            raise SystemExit("Invalid/empty dump range.")
        port.write(f"dump {address} {length}\n".encode())
        header = line_until(port, b"UWDUMP ", args.timeout).split()
        if header != [b"UWDUMP", str(address).encode(), str(length).encode()]:
            raise RuntimeError("Unexpected dump header")
        temporary = args.output.with_name(args.output.name + ".part")
        if temporary.exists():
            raise SystemExit(f"Partial output already exists: {temporary}")
        left = length
        last_progress = time.monotonic()
        with temporary.open("xb") as stream:
            while left:
                chunk = port.read(min(left, 4096))
                if chunk:
                    stream.write(chunk)
                    left -= len(chunk)
                    last_progress = time.monotonic()
                elif time.monotonic() - last_progress > args.timeout:
                    raise TimeoutError(f"Dump interrupted, {left} bytes missing; partial data saved to {temporary}")
        temporary.replace(args.output)
        print(f"Saved {length} bytes to {args.output}. Run decode_log.py to verify CRC and export CSV.")
if __name__ == "__main__":
    main()