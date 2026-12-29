#!/usr/bin/env python3
"""Plays an RPM build inside the sfos-native container and checks what a player gets.

    python3 run_tests.py <harbour-chocolate-doom-*.rpm> [folder for screenshots]

The game runs in fakelipstick, a stand-in for the Sailfish OS compositor that
behaves like the Jolla Phone 2026. Exit code 0 only if every check passes.
It cannot check: how the picture feels in the hand, sound, speed, real touch.
"""
import re
import struct
import subprocess
import sys
import zlib
from pathlib import Path

DOCKER = str(Path.home() / ".orbstack/bin/docker")
BOX = "sfos-native"
W = "/tmp/doomtest"                      # everything lives here in the container
WADS = Path.home() / "dev/doom-sailfish/iwads"
HERE = Path(__file__).resolve().parent
PW, PH, CUT = 1032, 2272, 86             # panel, camera cut-out
WIN = f"{PW}x{PH - CUT}"                 # 1032x2186, the size the phone gives apps

results = []


def check(name, ok, detail=""):
    results.append(ok)
    print(f"{'PASS' if ok else 'FAIL'}  {name}{'  (' + detail + ')' if detail else ''}", flush=True)


def box(cmd, user="sdk"):
    p = subprocess.run([DOCKER, "exec", "-u", user, BOX, "sh", "-c", cmd],
                       capture_output=True, text=True, errors="replace")
    return p.returncode, p.stdout + p.stderr


def put(src, dst):
    subprocess.run([DOCKER, "cp", "-q", str(src), f"{BOX}:{dst}"], check=True)


def setup(rpm):
    box(f"rm -rf {W}/app {W}/run-* {W}/test /tmp/touch-geo.log; mkdir -p {W}/app {W}/wads {W}/gl", "root")
    put(HERE, f"{W}/test")
    put(rpm, f"{W}/app.rpm")
    for wad in ("freedoom1.wad", "freedoom2.wad"):
        if box(f"test -f {W}/wads/{wad}")[0]:
            put(WADS / wad, f"{W}/wads/{wad}")
    code, out = box(f"""set -e
        cd {W}/app && rpm2cpio ../app.rpm | cpio -idm 2>/dev/null
        cd {W}/test
        wayland-scanner server-header xdg-shell.xml xdg-shell-server-protocol.h
        wayland-scanner private-code xdg-shell.xml xdg-shell-protocol.c
        gcc -O1 -w -o fakelipstick fakelipstick.c xdg-shell-protocol.c $(pkg-config --cflags --libs wayland-server)
        gcc -shared -fPIC -O1 -o earlypump.so earlypump.c -ldl
        if [ ! -f {W}/gl/usr/lib64/dri/swrast_dri.so ]; then
            zypper --non-interactive --pkg-cache-dir {W}/gl/cache download mesa-llvmpipe-dri-swrast-driver >/dev/null
            cd {W}/gl && rpm2cpio $(find cache -name '*.rpm') | cpio -idm 2>/dev/null
        fi
        test -f {W}/gl/usr/lib64/dri/swrast_dri.so
        chmod -R a+rwX {W}""", "root")
    if code:
        sys.exit("test setup failed:\n" + out)


def play(name, opts, game=None, early=False, args="-iwad freedoom2.wad -warp 1"):
    """One run. game: command below /usr/bin of the package. Returns a dict."""
    r = f"{W}/run-{name}"
    game = game or f"harbour-chocolate-doom -nogui -touch -touchdebug {args}"
    pre = f"{W}/test/earlypump.so" if early else ""
    _, out = box(f"""rm -rf {r} /tmp/touch-geo.log; mkdir -p {r}/rt {r}/home/.local/share/games; chmod 700 {r}/rt
        ln -s {W}/wads {r}/home/.local/share/games/doom; cd {r}; export XDG_RUNTIME_DIR={r}/rt
        {W}/test/fakelipstick {opts} > compositor.log 2>&1 & C=$!
        sleep 0.4
        HOME={r}/home WAYLAND_DISPLAY=fakelipstick SDL_VIDEODRIVER=wayland SDL_AUDIODRIVER=dummy \
        LD_PRELOAD={pre} LD_LIBRARY_PATH={W}/app/usr/lib64/harbour-chocolate-doom \
        LIBGL_ALWAYS_SOFTWARE=1 LIBGL_DRIVERS_PATH={W}/gl/usr/lib64/dri \
        {W}/app/usr/bin/{game} > game.log 2>&1 & G=$!
        wait $C
        if kill -0 $G 2>/dev/null; then sleep 0.3; fi
        if kill -0 $G 2>/dev/null; then echo EXIT=running; kill $G; sleep 0.2; kill -9 $G 2>/dev/null
        else wait $G; echo EXIT=$?; fi
        echo ==COMP; cat compositor.log; echo ==GEO; cat /tmp/touch-geo.log 2>/dev/null; echo ==GAME; cat game.log""")
    exit_, rest = out.split("==COMP", 1)
    comp, rest = rest.split("==GEO", 1)
    geo, log = rest.split("==GAME", 1)
    sizes = re.findall(r"window buffer is now (\d+x\d+)", comp)
    return {"dir": r, "exit": (re.findall(r"EXIT=(\S+)", exit_) or ["?"])[0],
            "window": sizes[-1] if sizes else "none", "geo": geo.strip().splitlines(), "log": log}


def shot(run, name, held, folder):
    """Panel picture turned to the way the phone is held: 2272x1032 RGB."""
    p = subprocess.run([DOCKER, "exec", BOX, "cat", f"{run['dir']}/{name}.ppm"], capture_output=True)
    if p.returncode:
        return None
    px = p.stdout[-PW * PH * 3:]
    cols = []
    for x in range(PW):
        col = bytearray(PH * 3)
        for c in range(3):
            col[c::3] = px[x * 3 + c::PW * 3]
        cols.append(bytes(col))
    if held == 1:                        # camera right, left edge up
        rows = []
        for col in cols:
            rev = bytearray(len(col))
            for c in range(3):
                rev[c::3] = col[c::3][::-1]
            rows.append(bytes(rev))
    else:                                # camera left, right edge up
        rows = cols[::-1]
    if folder:
        small = b"".join(b"\0" + b"".join(r[i:i + 3] for i in range(0, PH * 3, 6)) for r in rows[::2])
        def chunk(t, d):
            return struct.pack(">I", len(d)) + t + d + struct.pack(">I", zlib.crc32(t + d))
        (folder / f"{run['dir'].rsplit('/run-', 1)[1]}-{name}.png").write_bytes(
            b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", PH // 2, PW // 2, 8, 2, 0, 0, 0))
            + chunk(b"IDAT", zlib.compress(small, 6)) + chunk(b"IEND", b""))
    return rows


def region(rows, held, u0, v0, u1, v1):
    """Pixels of a part of the 4:3 game picture, given as fractions of it."""
    left = (0 if held == 1 else CUT) + 405
    x0, x1 = int(left + u0 * 1376), int(left + u1 * 1376)
    return [rows[y][x * 3:x * 3 + 3] for y in range(int(v0 * PW), int(v1 * PW), 3) for x in range(x0, x1, 3)]


def red(pixels):
    return sum(1 for p in pixels if p[0] > 130 and p[1] < 70 and p[2] < 70)


def ammo(rows, held):
    """The big red ammo number, bottom left of an upright picture."""
    return region(rows, held, 0.0, 0.85, 0.15, 0.96)


def differ(a, b):
    return sum(1 for p, q in zip(a, b) if max(abs(p[i] - q[i]) for i in range(3)) > 40) / len(a)


def at(u, v):
    """Drawing position (fractions, landscape, camera left) -> window pixel."""
    return f"{int((1 - v) * PW)},{int(u * (PH - CUT))}"


def main():
    if len(sys.argv) < 2:
        sys.exit(__doc__)
    folder = Path(sys.argv[2]) if len(sys.argv) > 2 else None
    if folder:
        folder.mkdir(parents=True, exist_ok=True)
    setup(sys.argv[1])

    # The compositor's second resize lands before or after the game throws
    # away its startup events. Over SSH the phone gave "early", from the icon
    # "late". Both have to end in the same picture.
    for early in (True, False):
        for held, how in ((0, "upright"), (3, "camera left"), (1, "camera right")):
            name = f"{'early' if early else 'late'}-{how.replace(' ', '-')}"
            r = play(name, f"--delay 150 --transform {held} --shot 5000:end --quit 5300".replace(":end", ":end.ppm"),
                     early=early)
            check(f"{name}: window keeps its size", r["window"] == WIN, r["window"])
            rows = shot(r, "end", held, folder)
            digits = red(ammo(rows, held)) if rows and r["window"] == WIN else 0
            check(f"{name}: picture fills the height, upright", digits > 150, f"ammo digits: {digits} px")
            bar = rows[PW // 2][300 * 3:300 * 3 + 3] if rows else b"?"
            check(f"{name}: side bars are black", bar == b"\0\0\0")

    r = play("no-screen-size", "--delay 150 --transform 3 --phys 0x0 --shot 5000:end.ppm --quit 5300")
    rows = shot(r, "end", 3, folder)
    check("upright even if the phone reports no physical size", bool(rows) and red(ammo(rows, 3)) > 150)

    r = play("turn", "--delay 150 --transform 3 --transform-at 4000:1 --shot 5500:end.ppm --quit 5800")
    rows = shot(r, "end", 1, folder)
    check("turning the phone round turns the picture", bool(rows) and red(ammo(rows, 1)) > 150)

    # Buttons, in the order a player would use them, then quit from the menu.
    steps = [("start", None), ("prev", (0.859, 0.26)), ("next", (0.955, 0.26)), ("fire", (0.907, 0.80)),
             ("menu", (0.907, 0.08)), ("enter", (0.907, 0.80)), ("back", (0.907, 0.29))]
    opts, t = "--delay 150 --transform 3", 3400
    for name, pos in steps:
        if pos:
            opts += f" --tap {t}:{at(*pos)}"
        t += 1300
        opts += f" --shot {t}:{name}.ppm"
        t += 100
    up = f"{at(0.5, 0.60)},{at(0.5, 0.35)},150"
    opts += f" --drag {t}:{up} --shot {t + 700}:quit.ppm --tap {t + 800}:{at(0.907, 0.80)}"
    opts += f" --tap {t + 1700}:{at(0.907, 0.54)} --quit {t + 6000}"
    r = play("buttons", opts)
    s = {n: shot(r, n, 3, folder) for n in [n for n, _ in steps] + ["quit"]}
    full = {n: region(v, 3, 0.1, 0.1, 0.9, 0.8) for n, v in s.items() if v}
    dig = {n: ammo(v, 3) for n, v in s.items() if v}
    if len(full) == 8:
        check("< takes out the fist (no ammo number)", red(dig["start"]) > 150 and red(dig["prev"]) < 20)
        check("> brings the pistol back", red(dig["next"]) > 150)
        check("F fires (ammo number changes)", differ(dig["next"], dig["fire"]) > 0.02,
              f"{differ(dig['next'], dig['fire']):.0%} of it")
        check("M opens the menu", differ(full["fire"], full["menu"]) > 0.05)
        check("E enters the submenu", differ(full["menu"], full["enter"]) > 0.05)
        check("B goes back", differ(full["menu"], full["back"]) < 0.03)
        check("swipe up moves the menu cursor", 0.0005 < differ(full["back"], full["quit"]) < 0.05)
    else:
        check("button run took all screenshots", False, f"{len(full)} of 8")
    check("Quit Game, then Y, ends the game cleanly", r["exit"] == "0", f"exit {r['exit']}")

    r = play("move", f"--delay 150 --transform 3 --shot 3400:a.ppm --drag 3500:{at(0.15, 0.7)},{at(0.15, 0.35)},900"
                     f" --shot 5200:b.ppm --drag 5300:{at(0.50, 0.5)},{at(0.72, 0.5)},500 --shot 6600:c.ppm --quit 6800")
    v = {n: region(rows, 3, 0.1, 0.1, 0.9, 0.55) for n in "abc" if (rows := shot(r, n, 3, folder))}
    ok = len(v) == 3
    check("left thumb walks", ok and differ(v["a"], v["b"]) > 0.10, f"{differ(v['a'], v['b']):.0%} changed" if ok else "")
    check("right thumb looks", ok and differ(v["b"], v["c"]) > 0.10, f"{differ(v['b'], v['c']):.0%} changed" if ok else "")

    for n, title in ((1, "Phase 1"), (2, "Phase 2")):
        r = play(f"icon-{n}", "--delay 150 --transform 3 --shot 4000:end.ppm --quit 4300",
                 game=f"harbour-chocolate-doom-launch {n}")
        rows = shot(r, "end", 3, folder)
        check(f"Doom {n} icon starts Freedoom {title}", title in r["log"] and r["window"] == WIN)

    bad = results.count(False)
    print(f"\n{'ALL ' + str(len(results)) + ' CHECKS PASS' if not bad else str(bad) + ' of ' + str(len(results)) + ' CHECKS FAIL'}")
    sys.exit(1 if bad else 0)


if __name__ == "__main__":
    main()
