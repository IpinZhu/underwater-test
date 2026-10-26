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

def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("port", help="e.g. COM5")
    ap.add_argument("output", type=Path)
    ap.add_argument("--baud", type=int, default=115200)
    ap.add_argument("--address", type=lambda v: int(v, 0), default=0)
    ap.add_argument("--length", type=lambda v: int(v, 0))
    ap.add_argument("--timeout", type=float, default=60)
    args = ap.parse_args()
    try:
        import serial
    except ImportError as exc:
        raise SystemExit("Install optional dependency: python -m pip install pyserial") from exc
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
        end = int(re.search(rb"\bend=(\d+)", status).group(1))
        length = args.length if args.length is not None else end - args.address
        if args.address < 0 or length <= 0 or args.address + length > 32 * 1024 * 1024 - 4096:
            raise SystemExit("Invalid/empty dump range.")
        port.write(f"dump {args.address} {length}\n".encode())
        header = line_until(port, b"UWDUMP ", args.timeout).split()
        if header != [b"UWDUMP", str(args.address).encode(), str(length).encode()]:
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