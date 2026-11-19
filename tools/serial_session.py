#!/usr/bin/env python3
"""Log a serial port for a while and optionally send commands (stdlib only).

Usage: tools/serial_session.py <port> <seconds> [delay:command ...]
  e.g. tools/serial_session.py /dev/cu.usbmodem1101 20 5:tasks 7:log
Each command is sent as a line after <delay> seconds. Output lines are time-stamped.
The S3 built-in USB port disappears on reset; the logger reopens it (also after 10 s of silence).
"""
import os, select, sys, termios, time



def masked(cmd):
    """Hide passwords of `wifiadd <ssid> <password> [prio]` and `appass <password>` in what is printed."""
    import shlex
    if cmd.startswith("appass"):
        return "appass ***"
    if not cmd.startswith("wifiadd"):
        return cmd
    try:
        w = shlex.split(cmd)
    except ValueError:
        return "wifiadd ***"
    if len(w) >= 3:
        w[2] = "***"
    return " ".join(shlex.quote(x) for x in w)

def open_port(path):
    fd = os.open(path, os.O_RDWR | os.O_NOCTTY | os.O_NONBLOCK)
    a = termios.tcgetattr(fd)
    a[0] = a[1] = a[3] = 0
    a[2] = termios.CS8 | termios.CREAD | termios.CLOCAL
    a[4] = a[5] = termios.B115200
    termios.tcsetattr(fd, termios.TCSANOW, a)
    return fd


def main():
    port, seconds = sys.argv[1], float(sys.argv[2])
    cmds = sorted((float(c.split(":", 1)[0]), c.split(":", 1)[1]) for c in sys.argv[3:])
    start = time.time()
    fd, buf = open_port(port), b""
    last_rx = time.time()
    while time.time() - start < seconds:
        now = time.time() - start
        while cmds and cmds[0][0] <= now:
            _, c = cmds.pop(0)
            try:
                os.write(fd, (c + "\n").encode())
                print(f"{now:7.2f} >>> {masked(c)}", flush=True)
            except OSError:
                pass
        try:
            r, _, _ = select.select([fd], [], [], 0.2)
            if not r and time.time() - last_rx > 10:
                # After a board reset the port can come back under the same name while this fd stays
                # silent: reopen it (the central prints every second).
                raise OSError("silent")
            if r:
                last_rx = time.time()
                chunk = os.read(fd, 4096)
                if not chunk:
                    raise OSError("closed")
                buf += chunk
                while b"\n" in buf:
                    line, buf = buf.split(b"\n", 1)
                    print(f"{time.time() - start:7.2f} {line.decode(errors='replace').rstrip()}", flush=True)
        except OSError:
            try:
                os.close(fd)
            except OSError:
                pass
            print(f"{time.time() - start:7.2f} --- port gone, waiting", flush=True)
            while time.time() - start < seconds:
                time.sleep(0.2)
                if os.path.exists(port):
                    try:
                        fd = open_port(port)
                        last_rx = time.time()
                        print(f"{time.time() - start:7.2f} --- port back", flush=True)
                        break
                    except OSError:
                        pass


if __name__ == "__main__":
    main()
