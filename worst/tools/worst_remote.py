#!/usr/bin/env python3
"""Worst remote harness: run Luau in the injected Roblox client and read its
print/warn output without touching the GUI.

The module mirrors executor print()/warn() into
    <install>\\.worst\\logs\\prints-<pid>.log
so this tool can both send scripts over the PDX1 control socket and tail the
console output the script produced.

Usage:
    python worst_remote.py status
    python worst_remote.py ping
    python worst_remote.py run <file.lua> [--wait 5] [--save out.log] [--pid N]
    python worst_remote.py exec "<luau>"  [--wait 5] [--save out.log] [--pid N]
    python worst_remote.py tail [--lines 80] [--pid N]
    python worst_remote.py watch [--seconds 30] [--save out.log] [--pid N]

Exit codes: 0 ok, 1 no instance / send failed, 2 script reported an error.
"""

import argparse
import ctypes
import glob
import json
import os
import socket
import struct
import sys
import time

ROOT = os.environ.get("WORST_ROOT") or r"C:\Users\joe\Documents\Worst\worst\dist"
INST_DIR = os.path.join(ROOT, ".worst", "instances")
LOG_DIR = os.path.join(ROOT, ".worst", "logs")

PDX1_MAGIC = 0x50445831
PDX2_MAGIC = 0x50445832
CMD_EXEC = 1
CMD_PING = 2

PROCESS_QUERY_LIMITED_INFORMATION = 0x1000


def pid_alive(pid):
    k32 = ctypes.windll.kernel32
    h = k32.OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, False, int(pid))
    if not h:
        return False
    code = ctypes.c_ulong(0)
    ok = k32.GetExitCodeProcess(h, ctypes.byref(code))
    k32.CloseHandle(h)
    return bool(ok) and code.value == 259  # STILL_ACTIVE


def load_instances():
    out = []
    for path in glob.glob(os.path.join(INST_DIR, "*.json")):
        try:
            with open(path, "r", encoding="utf-8") as f:
                d = json.load(f)
        except Exception:
            continue
        d["_path"] = path
        out.append(d)
    return out


def rank(d):
    in_game = str(d.get("place_id", "0")) not in ("0", "", "None")
    try:
        created = int(d.get("created_ms", "0") or 0)
    except Exception:
        created = 0
    return (in_game, created)


def pick(pid=None):
    insts = [d for d in load_instances() if pid_alive(d.get("pid", 0))]
    if pid is not None:
        insts = [d for d in insts if int(d.get("pid", 0)) == int(pid)]
    if not insts:
        return None
    insts.sort(key=rank, reverse=True)
    return insts[0]


def prints_path(inst):
    return os.path.join(LOG_DIR, "prints-%d.log" % int(inst["pid"]))


def file_size(path):
    try:
        return os.path.getsize(path)
    except OSError:
        return 0


def read_from(path, offset):
    try:
        with open(path, "rb") as f:
            f.seek(offset)
            return f.read()
    except OSError:
        return b""


def decode(data):
    return data.decode("utf-8", "replace")


def send(inst, script, cmd=CMD_EXEC, timeout=30):
    token = str(inst["token"]).encode("ascii")
    body = script.encode("utf-8")
    rid = int(time.time() * 1000) & 0xFFFFFFFFFFFF
    frame = (
        token
        + struct.pack(">I", PDX1_MAGIC)
        + struct.pack(">I", cmd)
        + struct.pack(">Q", rid)
        + struct.pack(">I", len(body))
        + body
    )
    s = socket.create_connection(("127.0.0.1", int(inst["port"])), timeout=10)
    try:
        s.settimeout(timeout)
        s.sendall(frame)
        hdr = b""
        while len(hdr) < 20:
            chunk = s.recv(20 - len(hdr))
            if not chunk:
                raise RuntimeError("control socket closed before response")
            hdr += chunk
        magic, got_rid, status, mlen = struct.unpack(">IQII", hdr)
        if magic != PDX2_MAGIC:
            raise RuntimeError("bad response magic 0x%08X" % magic)
        msg = b""
        while len(msg) < mlen:
            chunk = s.recv(min(65536, mlen - len(msg)))
            if not chunk:
                break
            msg += chunk
        return status, decode(msg)
    finally:
        s.close()


def emit_new(path, offset, save=None, quiet=False):
    data = read_from(path, offset)
    if not data:
        return offset
    text = decode(data)
    if save:
        with open(save, "a", encoding="utf-8", newline="") as f:
            f.write(text)
    if not quiet:
        for line in text.splitlines():
            print("[game] " + line)
    return offset + len(data)


def cmd_status(args):
    insts = load_instances()
    if not insts:
        print("no instance files in %s" % INST_DIR)
        return 1
    for d in sorted(insts, key=rank, reverse=True):
        alive = pid_alive(d.get("pid", 0))
        print(
            "pid=%-6s place=%-16s port=%-6s alive=%-5s id=%s"
            % (d.get("pid"), d.get("place_id"), d.get("port"), alive, d.get("id"))
        )
    best = pick()
    if best:
        print("selected pid=%s port=%s (prints: %s)" % (best["pid"], best["port"], prints_path(best)))
        return 0
    print("no live instance")
    return 1


def run_script(args, script, label):
    inst = pick(args.pid)
    if not inst:
        print("no live Roblox instance (is Worst injected?)", file=sys.stderr)
        return 1
    path = prints_path(inst)
    offset = file_size(path)
    print("-> pid=%s place=%s port=%s" % (inst["pid"], inst.get("place_id"), inst["port"]))
    try:
        status, msg = send(inst, script)
    except Exception as exc:
        print("send failed: %s" % exc, file=sys.stderr)
        return 1
    print("<- status=%d %s" % (status, msg))
    if status not in (0, 2):
        return 2
    idle = getattr(args, "idle", 3.0)
    if args.wait > 0 or idle > 0:
        start = time.time()
        soft_deadline = start + args.wait
        last_new = start
        last_off = offset
        while True:
            now = time.time()
            size = file_size(path)
            if size < offset:  # prints log was rotated/truncated by the module
                offset = 0
            new_off = emit_new(path, offset, args.save)
            if new_off != offset:
                offset = new_off
                last_new = now
            if now >= soft_deadline and now - last_new >= idle:
                break
            if now > start + 900:
                print("... hard timeout in tail", file=sys.stderr)
                break
            time.sleep(0.25)
    return 0


def cmd_run(args):
    with open(args.file, "r", encoding="utf-8", errors="replace") as f:
        script = f.read()
    return run_script(args, script, args.file)


def cmd_exec(args):
    return run_script(args, args.code, "<inline>")


def cmd_ping(args):
    inst = pick(args.pid)
    if not inst:
        print("no live Roblox instance", file=sys.stderr)
        return 1
    status, msg = send(inst, "", cmd=CMD_PING, timeout=10)
    print("pid=%s status=%d %s" % (inst["pid"], status, msg))
    return 0 if status == 0 else 2


def cmd_tail(args):
    inst = pick(args.pid)
    if not inst:
        print("no live Roblox instance", file=sys.stderr)
        return 1
    path = prints_path(inst)
    data = read_from(path, 0)
    lines = decode(data).splitlines()
    for line in lines[-args.lines:]:
        print(line)
    return 0


def cmd_watch(args):
    inst = pick(args.pid)
    if not inst:
        print("no live Roblox instance", file=sys.stderr)
        return 1
    path = prints_path(inst)
    offset = file_size(path)
    if args.from_start:
        offset = 0
    print("watching %s (pid %s) for %ss" % (path, inst["pid"], args.seconds))
    deadline = time.time() + args.seconds
    while time.time() < deadline:
        time.sleep(0.3)
        offset = emit_new(path, offset, args.save)
    return 0


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="cmd", required=True)

    p = sub.add_parser("status")
    p.set_defaults(func=cmd_status)

    p = sub.add_parser("ping")
    p.add_argument("--pid", type=int)
    p.set_defaults(func=cmd_ping)

    for name, fn in (("run", cmd_run), ("exec", cmd_exec)):
        p = sub.add_parser(name)
        if name == "run":
            p.add_argument("file")
        else:
            p.add_argument("code")
        p.add_argument("--wait", type=float, default=5.0, help="minimum seconds to keep tailing prints")
        p.add_argument("--idle", type=float, default=3.0, help="stop after this many quiet seconds past --wait")
        p.add_argument("--save", help="append captured print lines to this file")
        p.add_argument("--pid", type=int)
        p.set_defaults(func=fn)

    p = sub.add_parser("tail")
    p.add_argument("--lines", type=int, default=80)
    p.add_argument("--pid", type=int)
    p.set_defaults(func=cmd_tail)

    p = sub.add_parser("watch")
    p.add_argument("--seconds", type=float, default=30.0)
    p.add_argument("--save")
    p.add_argument("--pid", type=int)
    p.add_argument("--from-start", action="store_true")
    p.set_defaults(func=cmd_watch)

    args = ap.parse_args()
    return args.func(args)


if __name__ == "__main__":
    sys.exit(main())
