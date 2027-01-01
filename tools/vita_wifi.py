#!/usr/bin/env python3
"""Reads files from the Vita over Wi-Fi, through vitacompanion's FTP server (port 1337).

    python vita_wifi.py ls ux0:data/vitasteamlink
    python vita_wifi.py get ux0:data/vitasteamlink/log.txt [local folder]
    python vita_wifi.py put VitaSteamLink.vpk ux0:VitaSteamLink.vpk
    python vita_wifi.py logs [local folder]     log.txt plus every crash dump of an app

The Vita has to be awake and on the network. VitaShell's own FTP mode uses the same port, so
only one of the two can run. Put the Vita's address into the environment variable VITA_IP, or into a
file vita_ip.txt next to this script. Standard library only.
"""
import ftplib
import os
import sys



def vita_address():
    if os.environ.get("VITA_IP"):
        return os.environ["VITA_IP"]
    try:
        with open(os.path.join(os.path.dirname(os.path.abspath(__file__)), "vita_ip.txt")) as f:
            return f.read().strip()
    except FileNotFoundError:
        sys.exit("Set VITA_IP, or write the Vita's address into tools/vita_ip.txt")


HOST = vita_address()
PORT = 1337


def remote(path):
    """ux0:data/x -> /ux0:/data/x, the form the server expects."""
    drive, _, rest = path.partition(":")
    return "/%s:/%s" % (drive, rest.lstrip("/"))


def connect():
    ftp = ftplib.FTP()
    ftp.connect(HOST, PORT, timeout=15)
    ftp.login()
    return ftp


def listing(ftp, path):
    lines = []
    ftp.cwd(remote(path))
    ftp.retrlines("LIST", lines.append)
    return lines


def get(ftp, path, folder):
    os.makedirs(folder, exist_ok=True)
    target = os.path.join(folder, path.replace(":", "/").rsplit("/", 1)[-1])
    with open(target, "wb") as f:
        ftp.retrbinary("RETR " + remote(path), f.write)
    print("%s -> %s (%d bytes)" % (path, target, os.path.getsize(target)))
    return target


def main():
    if len(sys.argv) < 2 or sys.argv[1] not in ("ls", "get", "put", "logs"):
        sys.exit(__doc__)
    command, args = sys.argv[1], sys.argv[2:]
    ftp = connect()
    if command == "ls":
        print("\n".join(listing(ftp, args[0])))
    elif command == "get":
        get(ftp, args[0], args[1] if len(args) > 1 else ".")
    elif command == "put":
        with open(args[0], "rb") as f:
            ftp.storbinary("STOR " + remote(args[1]), f)
        print("%s -> %s (%d bytes)" % (args[0], args[1], os.path.getsize(args[0])))
    else:
        folder = args[0] if args else "."
        get(ftp, "ux0:data/vitasteamlink/log.txt", folder)
        for line in listing(ftp, "ux0:data"):
            if "psp2core-" in line:
                get(ftp, "ux0:data/" + line.split()[-1], folder)
    ftp.quit()


if __name__ == "__main__":
    main()
