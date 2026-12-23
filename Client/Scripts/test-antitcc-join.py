#!/usr/bin/env python3
"""Check a player join on a local AntiTCC deathmatch server using the staged Linux client."""

import argparse
import io
from pathlib import Path
import re
import stat
import subprocess
import tempfile
import uuid


CLIENT = Path(__file__).resolve().parents[1]
BINARY = CLIENT / "Dist/Linux-Dev/OpenUT2k4/Binaries/Linux/OpenUT2k4"
STAMP = r"^\[[\d.:-]+\]\[ *\d+\]"
PLAY = STAMP + r"LogUE2Net: UE2NetPlay"
SCRIPT = re.compile(STAMP + r"LogUScript: ")
JOIN = re.compile(PLAY + r": (playing|spectating) on ")
SUMMARY_PREFIX = re.compile(PLAY + r" AntiTCC\b")
SUMMARY = re.compile(
    PLAY + r" AntiTCC: "
    r"playerJoin=([01]) scriptStarted=([01]) scriptError=([01]) scriptStopped=([01]) "
    r"integrityFailure=([01]) spawns=([0-9]{1,10}) final=([01])"
)
MAX_SERVER_BYTES = 8 * 1024 * 1024


def server_position(path):
    """Remember the file and offset before connecting. UCC can rotate its log."""
    info = path.stat()
    if not stat.S_ISREG(info.st_mode):
        raise OSError("Expected a regular server log")
    return info.st_dev, info.st_ino, info.st_size


def add_server_evidence(result, path, start, player):
    """Read only new records for the test player. Never return server-controlled text."""
    status, message = result
    unavailable = (status, message + " No matching server evidence was available.")
    try:
        dev, ino, end = server_position(path)
        offset = start[2]
        if start[:2] != (dev, ino) or not 0 < end - offset <= MAX_SERVER_BYTES:
            return unavailable
        # Include one byte before the interval so a partial record at launch
        # cannot turn a continuation of chat or another log line into evidence.
        begin = max(0, offset - 1)
        with path.open("rb") as stream:
            stream.seek(begin)
            data = stream.read(end - begin)
        if len(data) != end - begin or server_position(path)[:2] != (dev, ino):
            return unavailable
    except OSError:
        return unavailable
    # UCC can retain the tail of a log in its write buffer. Count only complete
    # lines and report a lower bound. Missing lines cannot prove acceptance.
    prefix = f"AntiTCC: Insecure Client: {player} failed an integrity check!".encode("ascii")
    rejected = False
    names = set()
    records = io.BytesIO(data)
    if offset:
        records.readline()
    for line in records:
        if not line.endswith(b"\n") or not line.startswith(prefix):
            continue
        rejected = True
        dll = re.fullmatch(rb" \(Illegal DLL package: ([^\r\n()]{1,255})\)\r?\n", line[len(prefix):])
        if dll:
            names.add(dll[1].lower())
    if not rejected:
        return unavailable
    if status == 0 and names:
        message += " The server also recorded an integrity failure."
    detail = (f"The server logged 'Illegal DLL package' for at least {len(names)} distinct "
              f"package name{'s' if len(names) != 1 else ''}." if names else
              "The server recorded an integrity failure for the test player.")
    return (1 if status == 0 else status), f"{message} {detail}"


def check_session(lines):
    """Only combine observations from a single join. Never echo arbitrary log text."""
    joined = False
    last = None
    errors = warnings = ignored = 0
    for line in lines:
        if "LogUE2Net: Warning: Cannot connect to 127.0.0.1:" in line and "cannot create a UDP socket" in line:
            return 2, "The client could not open a local UDP socket."
        join = JOIN.match(line)
        if join:
            if joined or join[1] != "playing":
                return 2, "Expected one player connection without a reconnect or spectator slot."
            joined = True
        # Report VM log records separately from the security actor's state.
        # Other mods can produce warnings and the VM coalesces repetitions.
        if joined and not (last and last[-1]) and (script := SCRIPT.match(line)):
            errors += line.startswith("Error:", script.end())
            warnings += line.startswith("Warning:", script.end())
            ignored += 'ConsoleCommand "' in line and line.rstrip().endswith('" (ignored)')
            continue
        if not SUMMARY_PREFIX.match(line):
            continue
        match = SUMMARY.fullmatch(line.rstrip())
        if not joined or not match or (last and last[-1]):
            return 2, "Incomplete or out-of-order AntiTCC summaries."
        current = tuple(map(int, match.groups()))
        # The session flags latch and the spawn count only increases within a join.
        if last and (current[0] != last[0] or any(a < b for a, b in zip(current[1:6], last[1:6]))):
            return 2, "Inconsistent AntiTCC summaries for the same join."
        last = current
    if not joined:
        return 2, "Expected one connection. Check the local server and map."
    if last is None or not last[-1]:
        return 2, "Missing final AntiTCC summary. Check the server settings and staged client version."
    player, started, error, stopped, failed, spawns, _ = last
    if not player:
        return 2, "The connection requested a spectator slot."
    counts = f" UnrealScript log records (errors {errors}, warnings {warnings}, ignored commands {ignored})."
    if failed:
        return 1, "The server reported an integrity failure for the local player." + counts
    if error or stopped or not started:
        return 1, "The client script failed to start cleanly, encountered an error or stopped." + counts
    if not spawns:
        return 1, "The script started. The client observed no local player spawn during the test." + counts
    return 0, f"The script started and the client observed {spawns} player spawn{'s' if spawns != 1 else ''}." + counts


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--port", type=int, default=7787)
    parser.add_argument("--seconds", type=int, default=90)
    parser.add_argument("--offscreen", action="store_true", help="Use the graphics device without opening a window")
    parser.add_argument("--server-log", type=Path, help="Also check new records in the local UCC System/server.log")
    args = parser.parse_args()
    if not 1 <= args.port <= 65535 or not 35 <= args.seconds <= 600:
        parser.error("Use a valid port and a test duration of 35 to 600 seconds.")
    if not BINARY.is_file():
        parser.error("Stage the Linux Development build first.")
    player = "OpenUCompat"
    if args.server_log:
        # A unique label separates this run from earlier, still-buffered server records.
        player = "OpenU" + uuid.uuid4().hex[:8]
        try:
            start = server_position(args.server_log)
        except OSError:
            parser.error("Use an existing, regular UCC server log.")

    # Use ordinary fire presses to request a spawn. Keep names, addresses and login data out of the report.
    with tempfile.TemporaryDirectory(prefix="openut-join-") as tmp:
        log = Path(tmp) / "client.log"
        commands = ";".join(f"{t}:fire;{t}.25:stopfire" for t in (6, 14, 22, 31, 45, 60))
        cmd = [
            str(BINARY), "OpenUT2k4", f"-basedir={BINARY.parent}", "-nosound", "-unattended",
            "-NoSplash", "-NoSaveConfig", f"-UE2Connect=127.0.0.1:{args.port}?Name={player}",
            f"-UE2NetPlayScript={commands}", f"-AutoQuit={args.seconds}", f"-abslog={log}",
            "-ExecCmds=t.MaxFPS 60",
        ]
        cmd += ["-RenderOffscreen", "-windowed", "-ResX=800", "-ResY=600"] if args.offscreen else ["-nullrhi"]
        try:
            run = subprocess.run(cmd, cwd=CLIENT, timeout=args.seconds + 60,
                                 stdout=subprocess.DEVNULL, stderr=subprocess.STDOUT)
            if run.returncode:
                return 2, f"The client exited abnormally ({run.returncode})."
            with log.open(encoding="utf-8-sig", errors="replace") as lines:
                result = check_session(lines)
            if args.server_log:
                return add_server_evidence(result, args.server_log, start, player)
            return result
        except subprocess.TimeoutExpired:
            return 2, "The client timed out before completing the test."
        except OSError:
            return 2, "Could not launch the client or read the test log."


if __name__ == "__main__":
    status, message = main()
    print(message)
    raise SystemExit(status)
