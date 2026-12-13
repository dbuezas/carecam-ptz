#!/usr/bin/env python3
"""Install, remove or check the CareCam add-ons over the network, from this computer.

    python3 addons/install.py CAMERA_IP status
    python3 addons/install.py CAMERA_IP install NAME [NAME...]
    python3 addons/install.py CAMERA_IP remove NAME [NAME...]
    python3 addons/install.py CAMERA_IP repeater SSID      the wifi-repeater's network (asks for its password;
                                                           1 to 32 bytes, and not "on" or "off")
    python3 addons/install.py CAMERA_IP repeater on|off    turns the wifi-repeater's access point on or off

NAME: web-page-on-port-80, onvif-zoom-switches-lens, speaker-volume-works, better-voice-prompts, wifi-repeater,
lights-only-when-watched, local-only.
Flash start-mods-at-boot once first (SD card, see start-mods-at-boot/README.md): without it the
add-ons work until the next reboot only.

How: the camera's root shell (the port-1300 command channel sets a root password, then telnet; the camera
keeps that password after a reboot; see ../firmware/README.md). The camera downloads the files with its own wget from
a small web server this script starts on this computer. Only Python's standard library is needed; the
binaries are built first if missing (arm-linux-musleabihf-gcc, bun).
"""
import functools, getpass, http.server, os, socket, subprocess, sys, threading, time

REPO = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
A = os.path.join(REPO, "addons")
UD = "/app/userdata"

# add-on -> files for /app/userdata (name on the camera -> path here); "boot": its boot step
ADDONS = {
    "web-page-on-port-80": {"files": {"carecam_ws": "webapp/dist/carecam_ws", "index.html": "webapp/dist/index.html"}},
    "onvif-zoom-switches-lens": {"files": {"apatch": "addons/shared/apatch/out/apatch"}},
    "speaker-volume-works": {"files": {"apatch": "addons/shared/apatch/out/apatch"}},
    "better-voice-prompts": {"files": {}},
    "wifi-repeater": {"files": {"repeaterd": "addons/wifi-repeater/repeaterd.sh",
                                "mdnsrelay": "addons/wifi-repeater/out/mdnsrelay",
                                "dhcpfwd": "addons/wifi-repeater/out/dhcpfwd",
                                "wifictl": "addons/wifi-repeater/out/wifictl"}},
    "lights-only-when-watched": {"files": {"lightsd": "addons/lights-only-when-watched/out/lightsd"}},
    "local-only": {"files": {"localonlyd": "addons/local-only/out/localonlyd"}},
}
BUILDS = {"webapp/dist": "webapp/build.sh", "addons/shared/apatch/out": "addons/shared/apatch/build.sh",
          "addons/wifi-repeater/out": "addons/wifi-repeater/build.sh",
          "addons/lights-only-when-watched/out": "addons/lights-only-when-watched/build.sh",
          "addons/local-only/out": "addons/local-only/build.sh"}
# how to stop an add-on right away (its boot step is gone at the next boot anyway)
STOP = {
    "web-page-on-port-80": "killall carecam_ws",
    # repeaterd takes its access point down on SIGTERM, but only after its current sleep (up to 5 s):
    # wait until it is gone, so a new one does not start beside it
    "wifi-repeater": "r() { for d in /proc/[0-9]*; do grep -q /app/userdata/repeaterd $d/cmdline 2>/dev/null && echo ${d#/proc/}; done; };"
                     " for p in $(r); do kill $p; done; n=0; while [ -n \"$(r)\" ] && [ $n -lt 15 ]; do sleep 1; n=$((n + 1)); done",
    "onvif-zoom-switches-lens": f"{UD}/apatch $(pidof apollo) revert zoomlens",
    "lights-only-when-watched": "killall lightsd",  # it gives the infrared pin back to apollo before it exits
    # localonlyd puts the stock filter tables back before it exits: wait until it is gone, so a new one does not
    # start beside it
    "local-only": "killall localonlyd;"
                  " n=0; while pidof localonlyd >/dev/null && [ $n -lt 10 ]; do sleep 1; n=$((n + 1)); done",
    # the boot step first (it would start the watcher again), then the watcher
    "speaker-volume-works": "for w in speaker-volume-works.sh volume; do for d in /proc/[0-9]*; do"
                            " grep -q $w $d/cmdline 2>/dev/null && kill ${d#/proc/}; done; done;"
                            f" {UD}/apatch $(pidof apollo) revert savedvolume",
}


# ---- the camera's shell ------------------------------------------------------------------------
class Cam:
    def __init__(self, ip):
        self.ip, self.pw = ip, "tmp" + str(int(time.time()) % 1000000)
        self.s = self._login()
        for _ in range(6):
            if self.s:
                break
            self._system(f'echo "root:{self.pw}" | chpasswd')
            time.sleep(2)
            self.s = self._login()
        if not self.s:
            sys.exit(f"no root shell on {self.ip} (ports 1300 and 23). Is it a CareCam on this network?")

    def _system(self, cmd):
        try:
            with socket.create_connection((self.ip, 1300), 4) as s:
                s.sendall(f"<SYSTEM>{cmd}</SYSTEM>".encode())
                s.settimeout(2)
                s.recv(200)
        except OSError:
            pass

    def _read(self, s, t):
        s.settimeout(t)
        buf = b""
        try:
            while True:
                c = s.recv(4096)
                if not c:
                    break
                buf += c
                rsp = bytearray()  # telnet negotiation: refuse every option
                i = 0
                while i + 2 < len(c):
                    if c[i] == 0xFF and c[i + 1] in (0xFB, 0xFD):
                        rsp += bytes([0xFF, 0xFE if c[i + 1] == 0xFB else 0xFC, c[i + 2]])
                        i += 3
                    else:
                        i += 1
                if rsp:
                    s.sendall(bytes(rsp))
        except socket.timeout:
            pass
        return buf

    def _login(self):
        try:
            s = socket.create_connection((self.ip, 23), 5)
        except OSError:
            return None
        self._read(s, 2)
        s.sendall(b"root\r\n")
        self._read(s, 1)
        s.sendall(self.pw.encode() + b"\r\n")
        if b"#" in self._read(s, 2):
            return s
        s.close()
        return None

    n = 0

    def run(self, cmd, timeout=120):
        """Run one shell command; returns (exit code, output). Reads until the end marker, no fixed wait."""
        self.n += 1  # a new marker each time: a late answer to an earlier, timed-out command is not taken as this one
        mark = f"__E{self.n}__ND"
        self.s.sendall(f"echo; M=__E{self.n}; {cmd}; echo ${{M}}__ND$?\r\n".encode())
        buf, end = b"", time.time() + timeout
        self.s.settimeout(1)
        while mark.encode() not in buf and time.time() < end:
            try:
                c = self.s.recv(4096)
            except socket.timeout:
                continue
            if not c:
                break
            buf += c
        text = buf.decode(errors="replace").replace("\r", "")
        if mark not in text:
            return -1, text
        body, rc = text.rsplit(mark, 1)
        lines = body.split("\n")[2:]  # drop the echoed command and the empty echo
        rc = rc.split()
        return int(rc[0]) if rc and rc[0].isdigit() else -1, "\n".join(lines).strip()

    def ok(self, cmd, what):
        rc, out = self.run(cmd)
        if rc != 0:
            sys.exit(f"failed: {what} (exit {rc})\n{out}")
        return out


# ---- a web server for the camera's wget --------------------------------------------------------
def my_ip_towards(ip):
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as s:
        s.connect((ip, 80))
        return s.getsockname()[0]


def serve(ip):
    class Quiet(http.server.SimpleHTTPRequestHandler):
        def log_message(self, *a):
            pass
    h = functools.partial(Quiet, directory=REPO)
    srv = http.server.ThreadingHTTPServer((my_ip_towards(ip), 0), h)
    threading.Thread(target=srv.serve_forever, daemon=True).start()
    return srv, f"http://{srv.server_address[0]}:{srv.server_address[1]}"


def build_missing(names):
    for n in names:
        for path in ADDONS[n]["files"].values():
            if not os.path.exists(os.path.join(REPO, path)):
                d = os.path.dirname(path)
                print(f"building {d} ...")
                subprocess.run([os.path.join(REPO, BUILDS[d])], check=True, stdout=subprocess.DEVNULL)


# ---- commands ----------------------------------------------------------------------------------
def boot_steps(cam):
    """The files in boot.d (a plain loop: the camera's ls colors its output)."""
    return cam.run(f"for f in {UD}/boot.d/*.sh; do [ -f \"$f\" ] && echo \"${{f##*/}}\"; done")[1].split()


def status(cam):
    rc, hook = cam.run("cat /app/abin/app_post.sh")
    print("start-mods-at-boot:", "flashed" if rc == 0 else "NOT flashed (add-ons stop at the next reboot)")
    on = boot_steps(cam)
    for n in ADDONS:
        if n == "better-voice-prompts":
            link = cam.run("readlink /app/res/wav")[1]
            state = {"voice_on": "installed", "voice_off": "installed (silent: volume 0)"}.get(link, "not installed")
        else:
            state = "installed" if f"{n}.sh" in on else "not installed"
        print(f"{n}: {state}")
    print(cam.run(f"df -k {UD} | tail -1")[1])


def base(cam, url):
    """boot.sh and boot.d, and the hook on cameras flashed before boot.d existed."""
    cam.ok(f"mkdir -p {UD}/boot.d", "make boot.d")
    put(cam, url, "boot.sh", "addons/start-mods-at-boot/boot.sh")
    rc, hook = cam.run("cat /app/abin/app_post.sh")
    if rc == 0 and "boot.sh" not in hook and "web.sh" in hook:  # my first flash ran /app/userdata/web.sh
        cam.ok(f"printf '#!/bin/sh\\nexec {UD}/boot.sh\\n' > {UD}/web.sh && chmod 755 {UD}/web.sh", "web.sh -> boot.sh")
    elif rc != 0:
        print("note: start-mods-at-boot is not flashed: this works until the next reboot")


def put(cam, url, name, path, mode="755"):
    cam.ok(f"cd {UD} && wget -q -O {name}.new {url}/{path} && chmod {mode} {name}.new && mv {name}.new {name} && sync",
           f"copy {name}")


def install(cam, url, names):
    if "speaker-volume-works" in names and "web-page-on-port-80" not in names \
            and "web-page-on-port-80.sh" not in boot_steps(cam):
        print("note: without web-page-on-port-80, Home Assistant cannot see speaker-volume-works and lowers TTS a second time")
    base(cam, url)
    for n in names:
        print(f"installing {n} ...")
        if n == "better-voice-prompts":
            files = ["setup.sh", "off/silent.wav"] + [f"on/{f}" for f in sorted(os.listdir(f"{A}/better-voice-prompts/on"))]
            cam.ok("rm -rf /tmp/voices && mkdir -p /tmp/voices/on /tmp/voices/off", "make /tmp/voices")  # intentional: scratch folder in RAM
            for f in files:
                cam.ok(f"wget -q -O /tmp/voices/{f} {url}/addons/better-voice-prompts/{f}", f"copy {f}")
            print(cam.ok("cd /tmp/voices && sh setup.sh >/dev/null && readlink /app/res/wav && rm -rf /tmp/voices", "setup.sh"))  # intentional: scratch folder
            continue
        for name, path in ADDONS[n]["files"].items():
            mode = "644" if name.endswith(".html") else "755"
            if n == "web-page-on-port-80" and name == "carecam_ws":
                cam.run("killall carecam_ws")  # a running binary cannot be replaced in place
            put(cam, url, name, path, mode)
        put(cam, url, f"boot.d/{n}.sh", f"addons/{n}/boot.sh")
        if n in STOP and n != "onvif-zoom-switches-lens":
            cam.run(STOP[n])
        cam.ok(f"({UD}/boot.d/{n}.sh >/dev/null 2>&1 &)", f"start {n}")
    time.sleep(3)
    status(cam)


def remove(cam, names):
    for n in names:
        if n == "better-voice-prompts":
            print("better-voice-prompts: the stock clips were replaced, so it cannot be removed here. Set the volume to 0"
                  " (with speaker-volume-works) to silence them, or write /app/res back from the card's backup/mtd5.bin.")
            continue
        cam.run(f"rm -f {UD}/boot.d/{n}.sh; sync")
        cam.run(STOP[n])
        if n == "speaker-volume-works":  # volume 0 may have left every sound on the silent set
            cam.run(f"[ -L /app/res/wav ] && ln -sfn voice_on /app/res/wav.new && mv /app/res/wav.new /app/res/wav;"
                    f" rm -f {UD}/volume")
        print(f"removed {n}")
    left = boot_steps(cam)
    if "web-page-on-port-80.sh" not in left:
        cam.run(f"rm -f {UD}/carecam_ws {UD}/index.html")
    if not {"onvif-zoom-switches-lens.sh", "speaker-volume-works.sh"} & set(left):
        cam.run(f"rm -f {UD}/apatch")
    if "wifi-repeater" in names:
        cam.run(f"cd {UD} && rm -f repeaterd mdnsrelay dhcpfwd wifictl repeater.conf")
    if "lights-only-when-watched" in names:
        cam.run(f"cd {UD} && rm -f lightsd lights-only-when-watched.conf")
    if "local-only" in names:  # the stock filter tables back first, even if localonlyd was not running
        cam.run(f"cd {UD} && ./localonlyd off; rm -f localonlyd local-only.conf")
    cam.run("sync")
    status(cam)


def repeater(cam, arg):
    """Changes /app/userdata/repeater.conf (key=value lines; repeaterd reads it every 5 s), keeping other keys."""
    conf = f"{UD}/repeater.conf"
    rc, old = cam.run(f"cat {conf} 2>/dev/null")
    keys = dict(line.split("=", 1) for line in old.splitlines() if "=" in line) if rc == 0 else {}
    if arg in ("on", "off"):
        keys["enabled"] = "1" if arg == "on" else "0"
    else:
        if not 1 <= len(arg.encode()) <= 32 or "\n" in arg:
            sys.exit("the network name must have 1 to 32 bytes")
        pw = getpass.getpass(f"WPA2 password for {arg} (8 to 63 bytes): ")
        if not 8 <= len(pw.encode()) <= 63 or "\n" in pw:  # hostapd counts bytes
            sys.exit("the password must have 8 to 63 bytes")
        keys.update(ssid=arg, enabled="1")
        keys["pass"] = pw
    args = " ".join("'" + f"{k}={v}".replace("'", "'\\''") + "'" for k, v in keys.items())  # one per line, shell-quoted
    cam.ok(f"umask 077; printf '%s\\n' {args} > {conf}.new && mv {conf}.new {conf} && sync", "write repeater.conf")
    print(f"wifi-repeater: {'off' if keys.get('enabled') == '0' else 'on'}, network {keys.get('ssid', '(none)')}"
          " (repeaterd applies it within 5 s)")


def main():
    if len(sys.argv) == 4 and sys.argv[2] == "repeater":
        repeater(Cam(sys.argv[1]), sys.argv[3])
        return
    if len(sys.argv) < 3 or sys.argv[2] not in ("status", "install", "remove"):
        sys.exit(__doc__)
    ip, cmd, names = sys.argv[1], sys.argv[2], sys.argv[3:]
    bad = [n for n in names if n not in ADDONS]
    if bad or (cmd != "status" and not names):
        sys.exit(f"unknown or missing add-on: {' '.join(bad)}\nadd-ons: {', '.join(ADDONS)}")
    cam = Cam(ip)
    if cmd == "status":
        status(cam)
    elif cmd == "install":
        build_missing(names)
        srv, url = serve(ip)
        try:
            install(cam, url, names)
        finally:
            srv.shutdown()
    else:
        remove(cam, names)


if __name__ == "__main__":
    main()
