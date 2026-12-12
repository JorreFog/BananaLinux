#!/usr/bin/env python3
"""The Store's package manager in BananaOS mode, on the PC: a stand-in handheld under a temporary folder, GitHub's
answers as files, eReaderDS as a made-up release. Checks where everything lands (/data/store/apps, the Apps shelf's
/data/store/tiles), that the catalog that came with the system is used while Banana's isn't on the network, that
a remove leaves the shelf's folder and a port of the same name alone, and that the apps that come with the system
(Döda Kvarter, Poketool) are listed as installed, a remove takes their tile off the menu
(/data/store/hidden-systems) and an install puts it back.
  python3 store/test-banana.py <rocknixds-store, with BananaOS's patches> [compiled BananaOS Store UI]
The UI (built with -DBANANA, headless) is also run once: leaving while a refresh is running must not wait for it."""
import errno
import hashlib
import importlib.machinery
import importlib.util
import io
import json
import os
import shutil
import subprocess
import sys
import tarfile
import tempfile
import time
import zipfile
from pathlib import Path

HERE = os.path.dirname(os.path.abspath(__file__))


def main(cli, ui=None):
    t = tempfile.mkdtemp(prefix="banana-store-")
    try:
        root = os.path.join(t, "root")
        os.makedirs(root + "/etc/banana")
        with open(root + "/etc/banana/version", "w") as f:
            f.write("0.4.2\n")
        os.makedirs(root + "/data/roms/ports")
        with open(root + "/data/roms/ports/eReaderDS.sh", "w") as f:
            f.write("the user's own port\n")
        os.makedirs(root + "/data/store/tiles")
        # Döda Kvarter's folder in the system with its VERSION; Poketool's without one (the system's version then)
        os.makedirs(root + "/usr/share/banana/apps/dodakvarter")
        os.makedirs(root + "/usr/share/banana/apps/bank")
        os.makedirs(root + "/usr/share/banana/apps/bshare")        # (Bshare: banana-ui's own page, its tile's folder)
        with open(root + "/usr/share/banana/apps/dodakvarter/VERSION", "w") as f:
            f.write("0.3.0\n")
        # the Store as the package installs it: the tool, the catalog and its pictures beside it
        share = os.path.join(t, "share")
        shutil.copytree(os.path.join(HERE, "apps"), os.path.join(share, "apps"))
        shutil.copy(os.path.join(HERE, "catalog.json"), share)
        shutil.copy(cli, os.path.join(share, "rocknixds-store"))
        # eReaderDS 1.2.3 as a release
        z = os.path.join(t, "dl", "v1.2.3", "eReaderDS-v1.2.3.zip")
        os.makedirs(os.path.dirname(z))
        with zipfile.ZipFile(z, "w") as zf:
            zf.writestr("Ports/eReaderDS.sh", "#!/bin/bash\nexec \"$(dirname \"$0\")/eReaderDS/launch.sh\"\n")
            zf.writestr("Ports/eReaderDS/launch.sh", "#!/bin/bash\necho reading\n")
            zf.writestr("Ports/eReaderDS/app/version.lua", 'return "1.2.3"\n')
            zf.writestr("Ports/eReaderDS/runtime/love.aarch64", "elf\n")
            zf.write(os.path.join(HERE, "apps/ereaderds/icon.png"), "Ports/eReaderDS/icon.png")
        digest = hashlib.sha256(open(z, "rb").read()).hexdigest()
        api = os.path.join(t, "api", "casualducko", "eReaderDS.json")
        os.makedirs(os.path.dirname(api))
        with open(api, "w") as f:
            json.dump([{"tag_name": "v1.2.3", "body": "## New\n- pages", "assets": [
                {"name": "eReaderDS-v1.2.3.zip", "size": os.path.getsize(z), "digest": "sha256:" + digest}]}], f)
        env = dict(os.environ, RNDS_STORE_PLATFORM="banana", RNDS_STORE_ROOT=root, RNDS_STORE_DEVICE="rgds-plus",
                   RNDS_STORE_MAIN_CATALOG="file://" + t + "/nowhere/catalog.json",
                   RNDS_STORE_API="file://" + t + "/api/{repo}.json",
                   RNDS_STORE_DOWNLOAD="file://" + t + "/dl/{tag}/{asset}")
        env.pop("RNDS_STORE_DATA", None)

        def run(*a):
            r = subprocess.run([sys.executable, os.path.join(share, "rocknixds-store")] + list(a), env=env,
                               stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
            return r.stdout

        fails = []

        def check(ok, what):
            print(("ok   " if ok else "FAIL ") + what)
            if not ok:
                fails.append(what)

        if ui is not None:
            binary = Path(ui).read_bytes()
            location = b"on the home row, in Apps, or in Ports"
            check(b"Installed: its tile is " + location in binary,
                  "the installed toast lists the home row, Apps, and Ports")
            check(b"Its tile is " + location + b" when you leave the Store." in binary,
                  "the install completion lists the home row, Apps, and Ports")
            # leaving while the refresh is still running ends it, and the Store goes at once (#440): the package
            # manager here answers "refresh" after 20 s, everything else as the real one does
            slow = os.path.join(t, "slow-cli")
            with open(slow, "w") as f:
                f.write('#!/bin/sh\n[ "$1" = refresh ] || exec "%s" "%s" "$@"\nsleep 20\necho OK\n'
                        % (sys.executable, os.path.join(share, "rocknixds-store")))
            os.chmod(slow, 0o755)
            os.chmod(ui, 0o755)
            os.makedirs(t + "/dkdata")
            began = time.monotonic()
            try:
                subprocess.run([ui, "--backend", "headless", "--script", "wait 20; quit"], timeout=12,
                               env=dict(env, RNDS_STORE_CLI=slow, DK_DATA=t + "/dkdata"),
                               stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
                check(time.monotonic() - began < 8, "quitting during a refresh doesn't wait for it (%.1f s)"
                      % (time.monotonic() - began))
            except subprocess.TimeoutExpired:
                check(False, "quitting during a refresh doesn't wait for it (still running after 12 s)")
            subprocess.run(["pkill", "-f", slow], check=False)

        o = run("refresh")
        check(o.strip().endswith("OK"), "refresh with the catalog that came with the system: " + o.strip())
        check(os.path.exists(root + "/data/store/data/latest.json"), "the cache in /data/store/data")
        check(os.path.exists(root + "/data/store/data/media/ereaderds/icon.raw"), "the icon from the catalog beside it")
        o = run("list")
        check("\tereaderds\t" in o and "\tinstall\t" in o, "list: eReaderDS to install")
        o = run("install", "ereaderds")
        check(o.strip().splitlines()[-1].startswith("DONE"), "install: " + o.strip().splitlines()[-1])
        app = root + "/data/store/apps/ereaderds"
        check(os.path.isfile(app + "/eReaderDS/launch.sh"), "the app in /data/store/apps/ereaderds")
        entry = root + "/data/store/tiles/eReaderDS.sh"
        text = open(entry).read() if os.path.exists(entry) else ""
        check("exec " in text and app + "/eReaderDS.sh" in text and "swaymsg" not in text,
              "the Apps shelf's entry starts the app's own script, no sway")
        gl = open(root + "/data/store/tiles/gamelist.xml").read() if os.path.exists(root + "/data/store/tiles/gamelist.xml") else ""
        check("<path>./eReaderDS.sh</path>" in gl and "<image>./images/ereaderds-icon.png</image>" in gl
              and os.path.isfile(root + "/data/store/tiles/images/ereaderds-icon.png"),
              "its line and picture (named for the app) in the shelf's gamelist.xml")
        check(open(root + "/data/roms/ports/eReaderDS.sh").read() == "the user's own port\n", "the user's port untouched")
        check(not os.path.exists(root + "/storage"), "nothing under /storage")
        o = run("list")
        check("\t1.2.3\t" in o and "\tinstalled\t" in o, "list: 1.2.3 installed")
        o = run("remove", "ereaderds")
        check(o.strip().endswith("DONE"), "remove: " + o.strip())
        check(not os.path.exists(entry) and not os.path.exists(app), "the entry and the app gone")
        check(os.path.isdir(root + "/data/store/tiles"), "the shelf's folder stays (the menu watches it)")
        check(open(root + "/data/roms/ports/eReaderDS.sh").read() == "the user's own port\n", "the user's port still there")
        def row(i):
            return next((ln.split("\t") for ln in run("list").splitlines() if ln.startswith("APP\t%s\t" % i)), [])

        # GBA DS (kyannon/gba-ds): its release zip as it is (GBA DS.sh, gba-ds/, images/ at the top), the app's folder
        # alone installed, its version from licenses/README.txt (it updates itself), its states and settings kept
        env["RNDS_STORE_DEVICE"] = "rgds"

        def gbads_zip(v):
            z = os.path.join(t, "dl", "v" + v, "gba-ds-v%s-linux-aarch64.zip" % v)
            os.makedirs(os.path.dirname(z))
            with zipfile.ZipFile(z, "w") as zf:
                zf.writestr("GBA DS.sh", "#!/bin/bash\nexec bash \"$(dirname \"$0\")/gba-ds/launch.sh\" \"$@\"\n")
                zf.writestr("images/GBA DS.png", "png\n")
                zf.writestr("gba-ds/gba-ds", "elf %s\n" % v)
                zf.writestr("gba-ds/launch.sh", "#!/bin/bash\necho gba\n")
                zf.writestr("gba-ds/banana-play.sh", "#!/bin/bash\necho play\n")
                zf.writestr("gba-ds/images/icon.png", "gba ds icon\n")
                zf.writestr("gba-ds/gba-ds.cfg", "rom_dir = /storage/roms/gba\nshow_all = 0\n")
                zf.writestr("gba-ds/cheats/README.txt", "cheats\n")
                zf.writestr("gba-ds/licenses/README.txt", "GBA DS %s is free software under the GNU General Public "
                            "License, version 3 only (GBA-DS-LICENSE.txt).\n" % v)
            return {"name": os.path.basename(z), "size": os.path.getsize(z),
                    "digest": "sha256:" + hashlib.sha256(open(z, "rb").read()).hexdigest()}

        rels = [{"tag_name": "v" + v, "body": "GBA DS " + v, "assets": [gbads_zip(v)]} for v in ("1.4.7", "1.4.6")]
        api = os.path.join(t, "api", "kyannon", "gba-ds.json")
        os.makedirs(os.path.dirname(api))
        with open(api, "w") as f:
            json.dump(rels, f)
        o = run("refresh")
        check(o.strip().endswith("OK"), "refresh with GBA DS's releases: " + o.strip())
        o = run("install", "gbads", "--version", "1.4.6")
        check(o.strip().splitlines()[-1] == "DONE 1.4.6", "install GBA DS 1.4.6: " + o.strip().splitlines()[-1])
        gb = root + "/data/store/apps/gbads"
        check(os.path.isfile(gb + "/gba-ds") and os.path.isfile(gb + "/launch.sh") and os.access(gb + "/gba-ds", os.X_OK),
              "GBA DS's folder in /data/store/apps/gbads, its program runnable")
        check(not os.path.exists(gb + "/gba-ds/gba-ds") and not os.path.exists(gb + "/GBA DS.sh"),
              "only the app's own folder (gba-ds/), not the Ports entry beside it")
        entry = root + "/data/store/tiles/GBADS.sh"
        text = open(entry).read() if os.path.exists(entry) else ""
        check("exec '%s/launch.sh'" % gb in text, "the Apps shelf's entry starts its launch.sh")
        gl = open(root + "/data/store/tiles/gamelist.xml").read()
        check("<path>./GBADS.sh</path>" in gl and "<image>./images/gbads-icon.png</image>" in gl,
              "its line and picture (named for the app) in the shelf's list")
        r = row("gbads")
        check(r[5:8] == ["1.4.6", "1.4.7", "update"], "list: 1.4.6 installed, 1.4.7 offered: %s" % r[5:8])
        # the player's states and settings, then an update
        os.makedirs(gb + "/states")
        with open(gb + "/states/Game.auto.state", "w") as f:
            f.write("state\n")
        with open(gb + "/gba-ds.cfg", "w") as f:
            f.write("show_all = 1\n")
        o = run("update", "gbads")
        check(o.strip().splitlines()[-1] == "DONE 1.4.7", "update GBA DS: " + o.strip().splitlines()[-1])
        check(open(gb + "/gba-ds").read() == "elf 1.4.7\n", "the new program")
        check(open(gb + "/states/Game.auto.state").read() == "state\n" and open(gb + "/gba-ds.cfg").read() == "show_all = 1\n",
              "the update keeps its states and the player's gba-ds.cfg")
        # it updated itself (its own updater writes the new files over the folder): the Store sees the new version
        with open(gb + "/licenses/README.txt", "w") as f:
            f.write("GBA DS 1.4.8 is free software under the GNU General Public License, version 3 only.\n")
        check(row("gbads")[5:8] == ["1.4.8", "1.4.7", "installed"], "updated by itself: 1.4.8 installed, nothing offered")
        # GBA DS and eReaderDS together (#239): both packages' pictures are icon.png, and the shelf keeps every app's
        # pictures in one images/ folder: each tile shows its own
        env["RNDS_STORE_DEVICE"] = "rgds-plus"
        imgs = root + "/data/store/tiles/images/"
        o = run("install", "ereaderds")
        check(o.strip().splitlines()[-1].startswith("DONE"), "install eReaderDS beside GBA DS: " + o.strip().splitlines()[-1])
        ereader_icon = open(os.path.join(HERE, "apps/ereaderds/icon.png"), "rb").read()

        def pictures_right(what):
            gl = open(root + "/data/store/tiles/gamelist.xml").read()
            check("<image>./images/gbads-icon.png</image>" in gl and "<image>./images/ereaderds-icon.png</image>" in gl
                  and os.path.isfile(imgs + "gbads-icon.png") and open(imgs + "gbads-icon.png").read() == "gba ds icon\n"
                  and os.path.isfile(imgs + "ereaderds-icon.png") and open(imgs + "ereaderds-icon.png", "rb").read() == ereader_icon,
                  what)
        pictures_right("GBA DS and eReaderDS each with its own picture")
        # as an older Store left them: both lines on images/icon.png, which holds the picture installed last; a
        # refresh (the Store opening) lists them again, each with its own, and the shared file goes
        for n in ("gbads-icon.png", "ereaderds-icon.png"):
            if os.path.exists(imgs + n):
                os.remove(imgs + n)
        with open(imgs + "icon.png", "w") as f:
            f.write("gba ds icon\n")
        gl = open(root + "/data/store/tiles/gamelist.xml").read()
        with open(root + "/data/store/tiles/gamelist.xml", "w") as f:
            f.write(gl.replace("./images/gbads-icon.png", "./images/icon.png").replace("./images/ereaderds-icon.png", "./images/icon.png"))
        o = run("refresh")
        check(o.strip().endswith("OK"), "refresh over an older Store's shelf: " + o.strip())
        pictures_right("after the refresh: each tile's own picture again")
        check(not os.path.exists(imgs + "icon.png"), "the shared icon.png no line shows any more is gone")
        o = run("remove", "ereaderds")
        check(o.strip().endswith("DONE") and not os.path.exists(imgs + "ereaderds-icon.png")
              and open(imgs + "gbads-icon.png").read() == "gba ds icon\n"
              and "<image>./images/gbads-icon.png</image>" in open(root + "/data/store/tiles/gamelist.xml").read(),
              "remove eReaderDS: its picture goes, GBA DS's stays")
        env["RNDS_STORE_DEVICE"] = "rgds"
        o = run("remove", "gbads")
        check(o.strip().endswith("DONE") and not os.path.exists(entry) and not os.path.exists(gb + "/gba-ds"),
              "remove GBA DS: its tile and program gone")
        check(not os.listdir(imgs), "and its picture: the shelf's images/ empty")
        check(os.path.isfile(gb + "/states/Game.auto.state") and os.path.isfile(gb + "/gba-ds.cfg"),
              "its states and settings stay")
        check(row("gbads")[7:8] == ["install"], "list: GBA DS to install again")
        # Banana Player (tonywei92/banana-player): its release zip as it is (Banana Player.sh, BananaPlayer/, media/box/
        # at the top, for the Ports shelf), the app's folder alone installed, its version from VERSION, the tile's
        # entry starting its launch.sh, its picture from share/banana-player; on both handhelds
        def bananaplayer_zip(v):
            z = os.path.join(t, "dl", "v" + v, "BananaPlayer-%s-aarch64.zip" % v)
            os.makedirs(os.path.dirname(z))
            with zipfile.ZipFile(z, "w") as zf:
                zf.writestr("Banana Player.sh", "#!/bin/bash\nexec \"$(dirname \"$0\")/BananaPlayer/launch.sh\" \"$@\"\n")
                zf.writestr("media/box/Banana Player.png", "png\n")
                zf.writestr("BananaPlayer/launch.sh", "#!/bin/bash\necho play\n")
                zf.writestr("BananaPlayer/bin/banana-player", "elf %s\n" % v)
                zf.writestr("BananaPlayer/lib/libmpv.so.2", "lib\n")
                zf.writestr("BananaPlayer/VERSION", v + "\n")
                zf.write(os.path.join(HERE, "apps/bananaplayer/icon.png"), "BananaPlayer/share/banana-player/icon.png")
            return {"name": os.path.basename(z), "size": os.path.getsize(z),
                    "digest": "sha256:" + hashlib.sha256(open(z, "rb").read()).hexdigest()}

        api = os.path.join(t, "api", "tonywei92", "banana-player.json")
        os.makedirs(os.path.dirname(api))
        with open(api, "w") as f:
            json.dump([{"tag_name": "v0.7.15", "body": "Banana Player 0.7.15", "assets": [bananaplayer_zip("0.7.15")]}], f)
        o = run("refresh")
        check(o.strip().endswith("OK"), "refresh with Banana Player's release: " + o.strip())
        check(row("bananaplayer")[5:8] == ["", "0.7.15", "install"], "list (RG DS): Banana Player 0.7.15 to install: %s"
              % row("bananaplayer")[5:8])
        o = run("install", "bananaplayer")
        check(o.strip().splitlines()[-1] == "DONE 0.7.15", "install Banana Player: " + o.strip().splitlines()[-1])
        bp = root + "/data/store/apps/bananaplayer"
        check(os.access(bp + "/bin/banana-player", os.X_OK) and os.access(bp + "/launch.sh", os.X_OK),
              "Banana Player's folder in /data/store/apps/bananaplayer, its program and launch.sh runnable")
        check(not os.path.exists(bp + "/BananaPlayer") and not os.path.exists(bp + "/Banana Player.sh"),
              "only the app's own folder (BananaPlayer/), not the Ports entry beside it")
        entry = root + "/data/store/tiles/BananaPlayer.sh"
        text = open(entry).read() if os.path.exists(entry) else ""
        check("exec '%s/launch.sh'" % bp in text, "the Apps shelf's entry starts its launch.sh")
        gl = open(root + "/data/store/tiles/gamelist.xml").read()
        check("<path>./BananaPlayer.sh</path>" in gl and "<image>./images/bananaplayer-icon.png</image>" in gl,
              "its line and picture (named for the app) in the shelf's list")
        check(row("bananaplayer")[5:8] == ["0.7.15", "0.7.15", "installed"], "list: 0.7.15 installed (its VERSION)")
        env["RNDS_STORE_DEVICE"] = "rgds-plus"
        check(row("bananaplayer")[7:8] == ["installed"], "the RG DS Plus: Banana Player installed too")
        o = run("remove", "bananaplayer")
        check(o.strip().endswith("DONE") and not os.path.exists(entry) and not os.path.exists(bp + "/bin/banana-player"),
              "remove Banana Player: its tile and program gone")
        # ---- 0.6.0: apps whose releases are laid out their own way ----
        with open(root + "/etc/banana/version", "w") as f:
            f.write("0.6.0\n")

        def asset(z):
            return {"name": os.path.basename(z), "size": os.path.getsize(z),
                    "digest": "sha256:" + hashlib.sha256(open(z, "rb").read()).hexdigest()}

        def release(repo, tag, assets):
            api = os.path.join(t, "api", repo + ".json")
            os.makedirs(os.path.dirname(api), exist_ok=True)
            with open(api, "w") as f:
                json.dump([{"tag_name": tag, "body": tag, "assets": assets}], f)

        # Pixelado Party (pixeladodev/pixelado-party): its zip as released, the app's folder with its own app.json
        # (check, launch tile.sh, post_install, pre_remove) beside its "Pixelado Party.sh"; its version in manifest
        def pixelado_zip(v):
            z = os.path.join(t, "dl", "v" + v, "pixelado-party-%s.zip" % v)
            os.makedirs(os.path.dirname(z), exist_ok=True)
            with zipfile.ZipFile(z, "w") as zf:
                zf.writestr("Pixelado Party.sh", "#!/bin/sh\nexec sh /data/store/apps/pixelado-party/tile.sh\n")
                zf.writestr("INSTALL.txt", "copy it\n")
                zf.writestr("pixelado-party/app.json", json.dumps({"check": "cores/ds/pixelado-core-bananads",
                            "launch": "tile.sh", "post_install": "post-install.sh", "pre_remove": "pre-remove.sh"}))
                zf.writestr("pixelado-party/manifest", "app_version=%s\nbananaos=0.5.3.4\n" % v)
                zf.writestr("pixelado-party/tile.sh", "#!/bin/sh\necho party\n")
                zf.writestr("pixelado-party/post-install.sh", "#!/bin/sh\necho \"$RNDS_STORE_VERSION\" > post-installed\n")
                zf.writestr("pixelado-party/pre-remove.sh", "#!/bin/sh\ntouch \"$(dirname \"$0\")/../pp-pre-removed\"\n")
                zf.writestr("pixelado-party/ui/pixelado-party", "elf\n")
                zf.writestr("pixelado-party/cores/ds/pixelado-core-bananads", "elf\n")
                zf.write(os.path.join(HERE, "apps/ereaderds/icon.png"), "pixelado-party/tile.png")
            return asset(z)

        release("pixeladodev/pixelado-party", "v0.1.1", [pixelado_zip("0.1.1")])
        env["RNDS_STORE_DEVICE"] = "rgds"
        o = run("refresh")
        check(o.strip().endswith("OK"), "refresh with Pixelado Party's release: " + o.strip())
        o = run("install", "pixelado-party")
        check(o.strip().splitlines()[-1] == "DONE 0.1.1", "install Pixelado Party (RG DS): " + o.strip().splitlines()[-1])
        pp = root + "/data/store/apps/pixelado-party"
        check(os.access(pp + "/tile.sh", os.X_OK) and os.access(pp + "/ui/pixelado-party", os.X_OK)
              and os.access(pp + "/cores/ds/pixelado-core-bananads", os.X_OK),
              "Pixelado Party in /data/store/apps/pixelado-party, its scripts and programs runnable")
        check(open(pp + "/post-installed").read() == "0.1.1\n", "its post-install.sh ran")
        entry = root + "/data/store/tiles/Pixelado Party.sh"
        text = open(entry).read() if os.path.exists(entry) else ""
        check("exec '%s/tile.sh'" % pp in text, "the Apps shelf's Pixelado Party.sh starts its tile.sh")
        check(row("pixelado-party")[5:8] == ["0.1.1", "0.1.1", "installed"], "list: 0.1.1 installed (manifest)")
        with open(pp + "/manifest", "w") as f:
            f.write("app_version=0.1.2\n")
        check(row("pixelado-party")[5:8] == ["0.1.2", "0.1.1", "installed"], "updated by itself: 0.1.2 installed")
        o = run("remove", "pixelado-party")
        check(o.strip().endswith("DONE") and not os.path.exists(entry) and not os.path.exists(pp)
              and os.path.exists(root + "/data/store/apps/pp-pre-removed"),
              "remove Pixelado Party: its pre-remove.sh ran, tile and folder gone")

        # Banana Kana (Parzival3971/banana-kana): a ports-style zip (Banana Kana.sh, BananaKana/, media/box/ side by side,
        # the script finding the folder beside itself): root "." installs all of it together; the progress backup
        # beside the app (BananaKana/progress-backup.txt, a keep inside a folder) is kept over an update and a remove
        def kana_zip(v):
            z = os.path.join(t, "dl", "v" + v, "BananaKana-%s-aarch64.zip" % v)
            os.makedirs(os.path.dirname(z), exist_ok=True)
            with zipfile.ZipFile(z, "w") as zf:
                zf.writestr("BananaKana/", "")
                zf.writestr("BananaKana/VERSION", v + "\n")
                zf.writestr("BananaKana/banana_kana", "elf %s\n" % v)
                zf.writestr("BananaKana/data/kana.tsv", "a\n")
                zf.writestr("Banana Kana.sh", "#!/bin/sh\nDIR=\"$(cd \"$(dirname \"$0\")\" && pwd)/BananaKana\"\n"
                            "cd \"$DIR\" && exec ./banana_kana\n")
                zf.write(os.path.join(HERE, "apps/bananakana/icon.png"), "media/box/Banana Kana.png")
            return asset(z)

        release("Parzival3971/banana-kana", "v0.9.0", [kana_zip("0.9.0")])
        o = run("refresh")
        with open(root + "/etc/banana/version", "w") as f:
            f.write("0.5.4.1\n")
        o = run("install", "bananakana")
        check("Needs BananaOS 0.6.0" in o, "Banana Kana on a BananaOS before 0.6.0 refused: " + o.strip().splitlines()[-1])
        with open(root + "/etc/banana/version", "w") as f:
            f.write("0.6.0\n")
        o = run("install", "bananakana")
        check(o.strip().splitlines()[-1] == "DONE 0.9.0", "install Banana Kana (RG DS): " + o.strip().splitlines()[-1])
        bk = root + "/data/store/apps/bananakana"
        check(os.access(bk + "/Banana Kana.sh", os.X_OK) and os.access(bk + "/BananaKana/banana_kana", os.X_OK)
              and os.path.isfile(bk + "/media/box/Banana Kana.png"),
              "the whole zip in /data/store/apps/bananakana: its script beside its folder, both runnable")
        check(not os.path.exists(bk + "/VERSION"), "no VERSION of the Store's own beside it (its own is BananaKana/VERSION)")
        entry = root + "/data/store/tiles/Banana Kana.sh"
        text = open(entry).read() if os.path.exists(entry) else ""
        check("exec '%s/Banana Kana.sh'" % bk in text, "the Apps shelf's entry starts its own Banana Kana.sh")
        gl = open(root + "/data/store/tiles/gamelist.xml").read()
        check("<path>./Banana Kana.sh</path>" in gl and "<image>./images/bananakana-Banana Kana.png</image>" in gl,
              "its line and picture (named for the app) in the shelf's list")
        check(row("bananakana")[5:8] == ["0.9.0", "0.9.0", "installed"], "list: 0.9.0 installed")
        os.makedirs(bk + "/BananaKana", exist_ok=True)
        with open(bk + "/BananaKana/progress-backup.txt", "w") as f:
            f.write("progress\n")
        release("Parzival3971/banana-kana", "v0.9.1", [kana_zip("0.9.1")])
        run("refresh")
        o = run("update", "bananakana")
        check(o.strip().splitlines()[-1] == "DONE 0.9.1", "update Banana Kana: " + o.strip().splitlines()[-1])
        check(os.path.isfile(bk + "/BananaKana/banana_kana") and open(bk + "/BananaKana/banana_kana").read() == "elf 0.9.1\n"
              and open(bk + "/BananaKana/progress-backup.txt").read() == "progress\n",
              "the new program, the progress backup kept")
        o = run("remove", "bananakana")
        left = sorted(os.path.relpath(os.path.join(dp, f), bk) for dp, _, fs in os.walk(bk) for f in fs) \
            if os.path.isdir(bk) else []
        check(o.strip().endswith("DONE") and not os.path.exists(entry) and left == ["BananaKana/progress-backup.txt"],
              "remove Banana Kana: its tile and program gone, the progress backup alone left: %s" % left)
        check(row("bananakana")[7:8] == ["install"], "list: Banana Kana to install again")
        shutil.rmtree(bk, ignore_errors=True)

        # EasyCast and EasyPSP (artmanul7): a .tar.gz with no folder of its own (runtime/<v>/, tiles/, media/), put in
        # place by their own installer (runtime/<v>/<id>_update.py --setup <package>: /data/banana/<id>, "current",
        # userdata, its tile in the Apps folder), as their Install-<App>.sh does. A stand-in for it here, which does
        # what theirs does, its root from <ID>_ROOT and the tile's folder under the test's root
        def easy_tgz(i, tile, v, setup_rc=0, wrote=None):
            z = os.path.join(t, "dl", "v" + v, "%s-%s-bananaos-aarch64.tar.gz" % (i, v))
            os.makedirs(os.path.dirname(z), exist_ok=True)
            tool = '''import os, shutil, sys
from pathlib import Path
pkg = Path(sys.argv[sys.argv.index("--setup") + 1])
ROOT = Path(os.environ.get("%(ID)s_ROOT", "/data/banana/%(id)s"))
src = next((pkg / "runtime").iterdir()); ver = src.name
if %(rc)d: print("RESULT error " + ver + " The GPU module is built for kernel x"); sys.exit(%(rc)d)
(ROOT / "runtime").mkdir(parents=True, exist_ok=True)
dst = ROOT / "runtime" / ver
if dst.exists(): shutil.rmtree(dst)
shutil.copytree(src, dst)
(ROOT / "userdata" / "logs").mkdir(parents=True, exist_ok=True)
old = (ROOT / "current").read_text().strip() if (ROOT / "current").exists() else ""
if old and old != ver: (ROOT / "previous").write_text(old + "\\n")
(ROOT / "current").write_text(%(wrote)s + "\\n")
for p in (ROOT / "runtime").iterdir():
    if p.name not in (ver, old): shutil.rmtree(p)
tiles = Path(os.environ["RNDS_STORE_ROOT"] + "/data/store/tiles")
shutil.copyfile(pkg / "tiles" / "%(tile)s.sh", tiles / "%(tile)s.sh")
print("RESULT installed " + ver)
''' % {"id": i, "ID": i.upper(), "tile": tile, "rc": setup_rc, "wrote": repr(wrote) if wrote else "ver"}
            with tarfile.open(z, "w:gz") as tf:
                for name, body, mode in (("runtime/%s/%s_update.py" % (v, i), tool, 0o755),
                                         ("runtime/%s/run.py" % v, "print('run')\n", 0o755),
                                         ("runtime/%s/VERSION" % v, v + "\n", 0o644),
                                         ("runtime/%s/mali_kbase.ko" % v, "ko\n", 0o644),
                                         ("tiles/%s.sh" % tile, "#!/bin/sh\nR=/data/banana/%s\nexec python3 \"$R/runtime/$(cat \"$R/current\")/run.py\"\n" % i, 0o755),
                                         ("media/%s.png" % i, "png\n", 0o644)):
                    data = body.encode()
                    ti = tarfile.TarInfo(name)
                    ti.size, ti.mode = len(data), mode
                    tf.addfile(ti, io.BytesIO(data))
            return asset(z)

        for i, tile, v in (("easycast", "EasyCast", "0.3.0"), ("easypsp", "EasyPSP", "0.0.2")):
            ec = root + "/data/banana/" + i
            entry = root + "/data/store/tiles/%s.sh" % tile
            release("artmanul7/" + i, "v" + v, [easy_tgz(i, tile, v)])
            env["RNDS_STORE_DEVICE"] = "rgds"
            run("refresh")
            if i == "easypsp":
                # EasyPSP 0.0.2 runs on the RG DS too (its menus made smaller for the 640x480 panels); the entry was
                # left the Plus's alone from 0.0.1, so the Store said "Not for this device" there
                check(row(i)[7:8] == ["install"], "EasyPSP on the RG DS: offered, not unsupported: %s" % row(i)[7:8])
                # a copy from Install-EasyPSP.sh 0.0.1 on the RG DS, settings and saves in userdata: the Store's
                # update keeps them and the version before stays as its previous
                os.makedirs(ec + "/runtime/0.0.1")
                os.makedirs(ec + "/userdata/home/psp/SAVEDATA")
                with open(ec + "/current", "w") as f:
                    f.write("0.0.1\n")
                with open(ec + "/userdata/home/psp/SAVEDATA/save.bin", "w") as f:
                    f.write("mine\n")
                check(row(i)[5:8] == ["0.0.1", v, "update"], "the RG DS's 0.0.1 found, %s offered: %s" % (v, row(i)[5:8]))
                o = run("update", i)
                check(o.strip().splitlines()[-1] == "DONE " + v, "update EasyPSP on the RG DS: " + o.strip().splitlines()[-1])
                check(open(ec + "/userdata/home/psp/SAVEDATA/save.bin").read() == "mine\n"
                      and open(ec + "/previous").read() == "0.0.1\n" and open(ec + "/current").read() == v + "\n",
                      "the RG DS: its saves kept, 0.0.1 as its previous, %s current" % v)
                o = run("remove", i)
                check(o.strip().endswith("DONE") and not os.path.exists(entry)
                      and open(ec + "/userdata/home/psp/SAVEDATA/save.bin").read() == "mine\n",
                      "remove EasyPSP on the RG DS: its tile gone, its saves stay")
                shutil.rmtree(ec)
            env["RNDS_STORE_DEVICE"] = "rgds-plus"
            # a fresh install: by its own installer, from the unpacked package
            o = run("install", i)
            check(o.strip().splitlines()[-1] == "DONE " + v, "install %s: %s" % (tile, o.strip().splitlines()[-1]))
            check(open(ec + "/current").read() == v + "\n" and os.path.isfile(ec + "/runtime/%s/run.py" % v)
                  and os.path.isdir(ec + "/userdata"), "%s in /data/banana/%s by its installer: current = %s" % (tile, i, v))
            check(not os.path.exists(ec + "/tiles") and not os.path.exists(ec + "/VERSION"),
                  "only what its installer put there (no copy of the package, no VERSION of the Store's)")
            check(os.path.isfile(entry) and "R=/data/banana/%s" % i in open(entry).read(),
                  "the Apps shelf's %s.sh is the one its installer wrote" % tile)
            gl = open(root + "/data/store/tiles/gamelist.xml").read()
            check("<path>./%s.sh</path>" % tile in gl, "its line in the shelf's list")
            check(row(i)[5:8] == [v, v, "installed"], "list: %s installed (current)" % v)
            # an older copy put there by Install-<App>.sh (settings in userdata), then the Store's update over it
            shutil.rmtree(ec)
            os.makedirs(ec + "/runtime/0.0.0")
            os.makedirs(ec + "/userdata/config")
            with open(ec + "/current", "w") as f:
                f.write("0.0.0\n")
            with open(ec + "/userdata/config/emu.cfg", "w") as f:
                f.write("mine\n")
            check(row(i)[5:8] == ["0.0.0", v, "update"], "an Install-%s.sh copy found, %s offered: %s"
                  % (tile, v, row(i)[5:8]))
            o = run("update", i)
            check(o.strip().splitlines()[-1] == "DONE " + v, "update %s: %s" % (tile, o.strip().splitlines()[-1]))
            check(open(ec + "/userdata/config/emu.cfg").read() == "mine\n" and open(ec + "/previous").read() == "0.0.0\n",
                  "its settings (userdata) kept, the version before as its previous")
            # its own updater (in the emulator's settings) puts the next version in place
            os.makedirs(ec + "/runtime/9.9.9")
            with open(ec + "/current", "w") as f:
                f.write("9.9.9\n")
            check(row(i)[5:8] == ["9.9.9", v, "installed"], "updated by itself: 9.9.9 installed, nothing offered")
            o = run("remove", i)
            check(o.strip().endswith("DONE") and not os.path.exists(entry) and not os.path.exists(ec + "/runtime")
                  and not os.path.exists(ec + "/current"), "remove %s: its tile and program gone" % tile)
            check(open(ec + "/userdata/config/emu.cfg").read() == "mine\n", "its settings and saves stay")
            shutil.rmtree(ec)
        # an installer that fails (a GPU module for another kernel), or installs another version: nothing installed
        release("artmanul7/easycast", "v0.3.1", [easy_tgz("easycast", "EasyCast", "0.3.1", setup_rc=1)])
        run("refresh")
        o = run("install", "easycast")
        check("FAIL Its installer failed (1)" in o and "GPU module" in o and row("easycast")[7:8] == ["install"]
              and not os.path.exists(root + "/data/store/tiles/EasyCast.sh"),
              "its installer failing: FAIL with its reason, nothing installed: " + o.strip().splitlines()[-1])
        release("artmanul7/easycast", "v0.3.2", [easy_tgz("easycast", "EasyCast", "0.3.2", wrote="0.2.0")])
        run("refresh")
        o = run("install", "easycast")
        check("FAIL Wrong version inside" in o, "its installer putting in another version: " + o.strip().splitlines()[-1])
        shutil.rmtree(root + "/data/banana/easycast", ignore_errors=True)
        for f in ("EasyCast.sh", "EasyPSP.sh"):
            if os.path.exists(root + "/data/store/tiles/" + f):
                os.remove(root + "/data/store/tiles/" + f)
        with open(root + "/etc/banana/version", "w") as f:
            f.write("0.4.2\n")
        env["RNDS_STORE_DEVICE"] = "rgds-plus"
        # the apps that come with the system
        hidden = root + "/data/store/hidden-systems"

        r = row("dodakvarter")
        check(r[5:8] == ["0.3.0", "0.3.0", "installed"], "list: Döda Kvarter 0.3.0 installed (its VERSION): %s" % r[5:8])
        r = row("bank")
        check(r[5:8] == ["0.4.2", "0.4.2", "installed"], "list: Poketool installed (the system's version): %s" % r[5:8])
        o = run("remove", "dodakvarter")
        check(o.strip().endswith("DONE"), "remove Döda Kvarter: " + o.strip())
        lines = open(hidden).read().split() if os.path.exists(hidden) else []
        check("dodakvarter" in lines and "rocknixdsbank" not in lines, "its system in hidden-systems, Bank's not")
        check(os.path.isfile(root + "/usr/share/banana/apps/dodakvarter/VERSION"), "nothing of it deleted")
        r = row("dodakvarter")
        check(r[5:8] == ["", "0.3.0", "install"], "list: Döda Kvarter to install: %s" % r[5:8])
        o = run("refresh")
        check(o.strip().endswith("OK"), "refresh with one taken off: " + o.strip())
        o = run("install", "dodakvarter")
        check(o.strip().splitlines()[-1] == "DONE 0.3.0", "install Döda Kvarter: " + o.strip().splitlines()[-1])
        check(os.path.exists(hidden) and "dodakvarter" not in open(hidden).read().split(), "its system out of hidden-systems")
        check(row("dodakvarter")[7:8] == ["installed"], "list: Döda Kvarter installed again")
        # Bshare (banana-ui's own page): installed with the system's version, removed and put back the same way
        r = row("bshare")
        check(r[5:8] == ["0.4.2", "0.4.2", "installed"], "list: Bshare installed (the system's version): %s" % r[5:8])
        o = run("remove", "bshare")
        check(o.strip().endswith("DONE") and "bshare" in open(hidden).read().split(), "remove Bshare: its system in hidden-systems")
        o = run("install", "bshare")
        check(o.strip().splitlines()[-1] == "DONE 0.4.2" and "bshare" not in open(hidden).read().split(), "install Bshare: its system out of hidden-systems")
        env["RNDS_STORE_DEVICE"] = "rgds"
        check(row("bank")[7:8] == ["installed"] and row("ereaderds")[7:8] == ["unsupported"],
              "the RG DS: Poketool installed, eReaderDS not for it")
        env["RNDS_STORE_DEVICE"] = "rgds-plus"
        # a line written by hand, as banana-ui reads it (case, spaces): hidden for the Store too, and install clears it
        with open(hidden, "w") as f:
            f.write("  # a note\n  DodaKvarter  \n")
        check(row("dodakvarter")[7:8] == ["install"], "a hand-written '  DodaKvarter  ' line: Döda Kvarter to install")
        o = run("install", "dodakvarter")
        check(o.strip().splitlines()[-1] == "DONE 0.3.0" and "dodakvarter" not in open(hidden).read().lower(),
              "install takes the hand-written line out")
        # a system without a built-in app's folder and no release of it in the catalog (Bshare): not installed, and
        # not installable
        os.rename(root + "/usr/share/banana/apps/bshare", root + "/usr/share/banana/apps/bshare.away")
        check(row("bshare")[5:8] == ["", "", "unavailable"], "Bshare's folder gone: unavailable: %s" % row("bshare")[5:8])
        o = run("install", "bshare")
        check("FAIL" in o and "bshare" not in open(hidden).read().split(),
              "install without its folder fails: " + o.strip().splitlines()[-1])
        os.rename(root + "/usr/share/banana/apps/bshare.away", root + "/usr/share/banana/apps/bshare")
        # BananaOS 0.5.3 on: Poketool no longer in the system (no folder), its release in the catalog: downloaded into
        # /data/store/apps/bank, on the Apps shelf, started by the system's run-bank with that folder; the bank on the
        # card (/data/apps/bank) is never touched
        os.makedirs(root + "/data/apps/bank")
        with open(root + "/data/apps/bank/bank.json", "w") as f:
            f.write("{}\n")
        z = os.path.join(t, "dl", "bank-v0.2.0", "rocknixds-bank-0.2.0-aarch64.tar.gz")
        os.makedirs(os.path.dirname(z))
        with tarfile.open(z, "w:gz") as tf:
            for name, body, mode in (("rocknixds-bank/rocknixds-bank", b"elf\n", 0o755), ("rocknixds-bank/VERSION", b"0.2.0\n", 0o644),
                                     ("rocknixds-bank/ROCKNIXDS Bank.sh", b"#!/bin/bash\nswaymsg\n", 0o755),
                                     ("rocknixds-bank/media/bank-image.png", open(os.path.join(HERE, "apps/bank/icon.png"), "rb").read(), 0o644)):
                ti = tarfile.TarInfo(name)
                ti.size, ti.mode = len(body), mode
                tf.addfile(ti, io.BytesIO(body))
        api = os.path.join(t, "api", "Bananalinux", "ROCKNIXDS.json")
        os.makedirs(os.path.dirname(api), exist_ok=True)
        with open(api, "w") as f:
            json.dump([{"tag_name": "bank-v0.2.0", "prerelease": True, "body": "Poketool", "assets": [
                {"name": os.path.basename(z), "size": os.path.getsize(z),
                 "digest": "sha256:" + hashlib.sha256(open(z, "rb").read()).hexdigest()}]}], f)
        hidden_before = open(hidden).read()
        os.rename(root + "/usr/share/banana/apps/bank", root + "/usr/share/banana/apps/bank.away")
        run("refresh")
        check(row("bank")[5:8] == ["", "0.2.0", "install"], "no Poketool in the system: 0.2.0 to install: %s" % row("bank")[5:8])
        o = run("install", "bank")
        check("FAIL Needs a newer BananaOS" in o and not os.path.exists(root + "/data/store/tiles/Poketool.sh"),
              "a system without run-bank refuses it: " + o.strip().splitlines()[-1])
        os.makedirs(root + "/usr/libexec/banana", exist_ok=True)
        with open(root + "/usr/libexec/banana/run-bank", "w") as f:
            f.write("#!/bin/sh\n")
        o = run("install", "bank")
        check(o.strip().splitlines()[-1] == "DONE 0.2.0", "install Poketool: " + o.strip().splitlines()[-1])
        bk = root + "/data/store/apps/bank"
        check(os.path.isfile(bk + "/rocknixds-bank") and os.access(bk + "/rocknixds-bank", os.X_OK), "the app in /data/store/apps/bank")
        entry = root + "/data/store/tiles/Poketool.sh"
        text = open(entry).read() if os.path.exists(entry) else ""
        check("exec /usr/libexec/banana/run-bank '/data/store/apps/bank' \"$@\"" in text and "swaymsg" not in text,
              "its Apps shelf entry runs the system's run-bank with its folder: " + text.strip().splitlines()[-1:][0] if text else "no entry")
        gl = open(root + "/data/store/tiles/gamelist.xml").read()
        check("<path>./Poketool.sh</path>" in gl and "<image>./images/bank-image.png</image>" in gl
              and os.path.isfile(root + "/data/store/tiles/images/bank-image.png"), "its line and picture on the shelf")
        check(open(hidden).read() == hidden_before, "hidden-systems left alone")
        check(row("bank")[5:8] == ["0.2.0", "0.2.0", "installed"], "list: Poketool 0.2.0 installed: %s" % row("bank")[5:8])
        o = run("remove", "bank")
        check(o.strip().endswith("DONE") and not os.path.exists(entry) and not os.path.exists(bk), "remove Poketool: entry and app gone")
        check(open(root + "/data/apps/bank/bank.json").read() == "{}\n", "the bank on the card untouched")
        os.rename(root + "/usr/share/banana/apps/bank.away", root + "/usr/share/banana/apps/bank")
        check(row("bank")[7:8] == ["installed"], "with its folder back in the system: the built-in one again")
        # PokeDaisy (pokedaisy.com): its PortMaster zip as it is (pokedaisy-portmaster-aarch64/{PokeDaisy.sh, pokedaisy/}),
        # only pokedaisy/ installed, started by the system's run-pokedaisy (its PokeDaisy.sh needs PortMaster); its saves
        # and games in /data/apps/pokedaisy are never touched. The pinned URL points at a file here for the test.
        with open(root + "/etc/banana/version", "w") as f:
            f.write("0.5.4.1\n")
        os.makedirs(root + "/data/apps/pokedaisy/saves")
        with open(root + "/data/apps/pokedaisy/saves/game.sav", "w") as f:
            f.write("a save\n")
        z = os.path.join(t, "dl", "pokedaisy", "pokedaisy-portmaster-aarch64.zip")
        os.makedirs(os.path.dirname(z))
        with zipfile.ZipFile(z, "w") as zf:
            zf.writestr("pokedaisy-portmaster-aarch64/PokeDaisy.sh", "#!/bin/bash\nsource control.txt\n")
            for name in ("pokedaisy-linux", "pokedaisy_ds_libretro.so"):
                i = zipfile.ZipInfo("pokedaisy-portmaster-aarch64/pokedaisy/" + name)
                i.external_attr = 0o100755 << 16
                zf.writestr(i, "elf\n")
            zf.write(os.path.join(HERE, "apps/pokedaisy/icon.png"), "pokedaisy-portmaster-aarch64/pokedaisy/cover.png")
        cat = json.load(open(os.path.join(share, "catalog.json")))
        pd = next(a for a in cat["apps"] if a["id"] == "pokedaisy")
        rel = dict(pd["release"], url="file://" + z, sha256=hashlib.sha256(open(z, "rb").read()).hexdigest(),
                   size=os.path.getsize(z))
        pd["release"] = dict(rel, version="1.6.2.2")   # what a handheld from before 1.7.0 has
        with open(os.path.join(share, "catalog.json"), "w") as f:
            json.dump(cat, f)
        run("refresh")
        check(row("pokedaisy")[7:8] == ["install"], "list: PokeDaisy to install: %s" % row("pokedaisy")[5:8])
        o = run("install", "pokedaisy")
        check("FAIL Needs a newer BananaOS" in o, "a system without run-pokedaisy refuses PokeDaisy: " + o.strip().splitlines()[-1])
        with open(root + "/usr/libexec/banana/run-pokedaisy", "w") as f:
            f.write("#!/bin/sh\n")
        o = run("install", "pokedaisy")
        check(o.strip().splitlines()[-1] == "DONE 1.6.2.2", "install PokeDaisy: " + o.strip().splitlines()[-1])
        pdd = root + "/data/store/apps/pokedaisy"
        check(os.access(pdd + "/pokedaisy-linux", os.X_OK) and not os.path.exists(pdd + "/PokeDaisy.sh")
              and not os.path.exists(root + "/data/roms/ports/PokeDaisy.sh"),
              "only its pokedaisy/ folder in /data/store/apps/pokedaisy, nothing in roms/ports")
        entry = root + "/data/store/tiles/PokeDaisy.sh"
        text = open(entry).read() if os.path.exists(entry) else ""
        check("exec /usr/libexec/banana/run-pokedaisy '/data/store/apps/pokedaisy' \"$@\"" in text,
              "its Apps shelf entry runs run-pokedaisy with its folder")
        check(row("pokedaisy")[5:8] == ["1.6.2.2", "1.6.2.2", "installed"], "list: PokeDaisy 1.6.2.2 installed: %s" % row("pokedaisy")[5:8])
        # 1.7.0 at pokedaisy.com replaces 1.6.2.2; the saves and games in /data/apps/pokedaisy stay
        pd["release"] = dict(rel, version="1.7.0")
        with open(os.path.join(share, "catalog.json"), "w") as f:
            json.dump(cat, f)
        run("refresh")
        check(row("pokedaisy")[5:8] == ["1.6.2.2", "1.7.0", "update"],
              "list: PokeDaisy 1.7.0 offered: %s" % row("pokedaisy")[5:8])
        o = run("update", "pokedaisy")
        check(o.strip().splitlines()[-1] == "DONE 1.7.0", "update PokeDaisy: " + o.strip().splitlines()[-1])
        check(open(pdd + "/VERSION").read() == "1.7.0\n" and os.access(pdd + "/pokedaisy-linux", os.X_OK),
              "PokeDaisy 1.7.0 in place")
        check(row("pokedaisy")[5:8] == ["1.7.0", "1.7.0", "installed"],
              "list: PokeDaisy 1.7.0 installed: %s" % row("pokedaisy")[5:8])
        check(open(root + "/data/apps/pokedaisy/saves/game.sav").read() == "a save\n", "its saves kept by the update")
        o = run("remove", "pokedaisy")
        check(o.strip().endswith("DONE") and not os.path.exists(entry) and not os.path.exists(pdd), "remove PokeDaisy: entry and app gone")
        check(open(root + "/data/apps/pokedaisy/saves/game.sav").read() == "a save\n", "PokeDaisy's saves untouched")
        # Pocket Native (the 3DS shelf's program): official upstream whovian64/pocket-native kit archive
        # (pocket-native-kit-{version}.zip, installed via setup into /data/store/apps/pocketnative with the full
        # runtime layout: pocket-native, power.sh, titles/, VERSION, licenses) so existing v0.6.0/v0.6.0.1 run-3ds
        # works without a firmware update; no tile of its own, the games are on the 3DS shelf; the kit's folder,
        # saves and config in roms/3ds are never touched.
        with open(root + "/etc/banana/version", "w") as f:
            f.write("0.6.0\n")
        pn_kit = root + "/data/roms/3ds/Pocket Native"
        os.makedirs(pn_kit + "/pocket-native/games/0004000000055D00/data")
        os.makedirs(pn_kit + "/pocket-native/config")
        with open(pn_kit + "/Game.sh", "w") as f:
            f.write("the user's game\n")
        with open(pn_kit + "/pocket-native/games/0004000000055D00/data/main", "w") as f:
            f.write("a 3ds save\n")
        with open(pn_kit + "/pocket-native/config/settings.toml", "w") as f:
            f.write("layout = 'BigTop'\n")

        def make_pn_kit(ver, broken=False):
            path = os.path.join(t, "dl", "v" + ver, "pocket-native-kit-%s.zip" % ver)
            os.makedirs(os.path.dirname(path), exist_ok=True)
            prefix = "pocket-native-kit-%s/" % ver
            files = [
                ("scripts/device/power.sh", "#!/bin/sh\n# power " + ver + "\n", 0o755),
                ("titles/0004000000055D00/profile.toml", "name = 'Pokemon X " + ver + "'\n", 0o644),
                ("titles/0004000000055D00/shaders.txt", "pc-only-shaders\n", 0o644),
                ("titles/0004000000055D00/overrides/memcpy.c", "/* pc-only */\n", 0o644),
                ("bin/aarch64/THIRD_PARTY_LICENSES.txt", "third-party\n", 0o644),
                ("LICENSE", "MIT\n", 0o644),
                ("CREDITS.md", "credits\n", 0o644),
                ("assets/fonts/OFL.txt", "OFL\n", 0o644),
                ("bin/3dsrecomp", "host-only\n", 0o755),
                ("pocket-native-kit.exe", "windows-only\n", 0o644),
            ]
            if not broken:
                files.insert(0, ("bin/aarch64/pocket-native", "pn-" + ver + "\n", 0o755))
            with zipfile.ZipFile(path, "w") as zf:
                for name, body, mode in files:
                    zi = zipfile.ZipInfo(prefix + name)
                    zi.external_attr = (0o100000 | mode) << 16
                    zf.writestr(zi, body)
            return path

        pn66 = make_pn_kit("0.6.6")
        api = os.path.join(t, "api", "whovian64", "pocket-native.json")
        os.makedirs(os.path.dirname(api), exist_ok=True)
        pn_rels = [{"tag_name": "v0.6.6", "body": "Pocket Native 0.6.6", "assets": [
            {"name": os.path.basename(pn66), "size": os.path.getsize(pn66),
             "digest": "sha256:" + hashlib.sha256(open(pn66, "rb").read()).hexdigest()}]}]
        with open(api, "w") as f:
            json.dump(pn_rels, f)
        # 1) Migration from an existing fork (0.6.1) installation without manual removal
        pnd = root + "/data/store/apps/pocketnative"
        os.makedirs(pnd + "/titles/x")
        for name, body, mode in (("pocket-native", "fork-0.6.1\n", 0o755), ("power.sh", "#!/bin/sh\n", 0o755),
                                 ("VERSION", "0.6.1\n", 0o644), ("titles/x/profile.toml", "x\n", 0o644)):
            p = os.path.join(pnd, name)
            with open(p, "w") as f:
                f.write(body)
            os.chmod(p, mode)
        run("refresh")
        check(row("pocketnative")[5:8] == ["0.6.1", "0.6.6", "update"],
              "list: Pocket Native 0.6.1 (fork) -> 0.6.6 (upstream) update offered: %s" % row("pocketnative")[5:8])
        o = run("update", "pocketnative")
        check(o.strip().splitlines()[-1] == "DONE 0.6.6", "migrate Pocket Native 0.6.1 -> 0.6.6: " + o.strip().splitlines()[-1])
        check(os.access(pnd + "/pocket-native", os.X_OK) and open(pnd + "/pocket-native").read() == "pn-0.6.6\n"
              and os.access(pnd + "/power.sh", os.X_OK) and "power 0.6.6" in open(pnd + "/power.sh").read()
              and open(pnd + "/titles/0004000000055D00/profile.toml").read() == "name = 'Pokemon X 0.6.6'\n"
              and open(pnd + "/VERSION").read().strip() == "0.6.6"
              and all(os.path.isfile(pnd + "/" + lf) for lf in ("THIRD_PARTY_LICENSES.txt", "LICENSE", "CREDITS.md", "OFL.txt"))
              and not os.path.exists(pnd + "/3dsrecomp") and not os.path.exists(pnd + "/pocket-native-kit.exe")
              and not os.path.exists(pnd + "/titles/0004000000055D00/shaders.txt")
              and not os.path.exists(pnd + "/titles/0004000000055D00/overrides"),
              "upstream runtime, power.sh, handheld-only profiles, licenses and VERSION in /data/store/apps/pocketnative")
        check(not any(n.lower().startswith("pocket") for n in os.listdir(root + "/data/store/tiles")), "no Apps shelf tile for it")
        check(row("pocketnative")[5:8] == ["0.6.6", "0.6.6", "installed"],
              "list: Pocket Native 0.6.6 installed after migration: %s" % row("pocketnative")[5:8])
        check(open(pn_kit + "/pocket-native/games/0004000000055D00/data/main").read() == "a 3ds save\n"
              and open(pn_kit + "/pocket-native/config/settings.toml").read() == "layout = 'BigTop'\n",
              "saves and config untouched by migration")
        # 2) Failed/incomplete upstream update preserves previous working 0.6.6 installation
        pn_bad = make_pn_kit("0.6.7", broken=True)
        pn_rels.insert(0, {"tag_name": "v0.6.7", "body": "Pocket Native 0.6.7 broken", "assets": [
            {"name": os.path.basename(pn_bad), "size": os.path.getsize(pn_bad),
             "digest": "sha256:" + hashlib.sha256(open(pn_bad, "rb").read()).hexdigest()}]})
        with open(api, "w") as f:
            json.dump(pn_rels, f)
        run("refresh")
        o = run("update", "pocketnative")
        check("FAIL" in o and "DONE" not in o, "broken Pocket Native update refused: " + o.strip().splitlines()[-1])
        check(open(pnd + "/pocket-native").read() == "pn-0.6.6\n" and open(pnd + "/VERSION").read().strip() == "0.6.6"
              and not os.path.exists(pnd + ".new") and not os.path.exists(pnd + ".old"),
              "failed update preserves previous working 0.6.6 installation cleanly")
        # 3) Subsequent valid upstream update (0.6.6 -> 0.6.7)
        pn67 = make_pn_kit("0.6.7")
        pn_rels[0]["assets"][0]["size"] = os.path.getsize(pn67)
        pn_rels[0]["assets"][0]["digest"] = "sha256:" + hashlib.sha256(open(pn67, "rb").read()).hexdigest()
        with open(api, "w") as f:
            json.dump(pn_rels, f)
        run("refresh")
        check(row("pocketnative")[5:8] == ["0.6.6", "0.6.7", "update"],
              "list: Pocket Native 0.6.6 -> 0.6.7 update offered: %s" % row("pocketnative")[5:8])
        o = run("update", "pocketnative")
        check(o.strip().splitlines()[-1] == "DONE 0.6.7", "update Pocket Native 0.6.6 -> 0.6.7: " + o.strip().splitlines()[-1])
        check(open(pnd + "/pocket-native").read() == "pn-0.6.7\n"
              and open(pnd + "/titles/0004000000055D00/profile.toml").read() == "name = 'Pokemon X 0.6.7'\n"
              and open(pnd + "/VERSION").read().strip() == "0.6.7",
              "Pocket Native updated to 0.6.7 with updated profiles")
        check(row("pocketnative")[5:8] == ["0.6.7", "0.6.7", "installed"],
              "list: Pocket Native 0.6.7 installed: %s" % row("pocketnative")[5:8])
        # 4) Remove and fresh install from upstream
        o = run("remove", "pocketnative")
        check(o.strip().endswith("DONE") and not os.path.exists(pnd), "remove Pocket Native: the program gone")
        check(open(pn_kit + "/Game.sh").read() == "the user's game\n"
              and open(pn_kit + "/pocket-native/games/0004000000055D00/data/main").read() == "a 3ds save\n"
              and open(pn_kit + "/pocket-native/config/settings.toml").read() == "layout = 'BigTop'\n",
              "the kit's games, saves and config untouched")
        check(row("pocketnative")[5:8] == ["", "0.6.7", "install"],
              "list: Pocket Native 0.6.7 to install fresh: %s" % row("pocketnative")[5:8])
        o = run("install", "pocketnative")
        check(o.strip().splitlines()[-1] == "DONE 0.6.7", "fresh install Pocket Native: " + o.strip().splitlines()[-1])
        check(os.access(pnd + "/pocket-native", os.X_OK) and os.access(pnd + "/power.sh", os.X_OK)
              and os.path.isfile(pnd + "/titles/0004000000055D00/profile.toml")
              and open(pnd + "/VERSION").read().strip() == "0.6.7",
              "fresh install places executable pocket-native, power.sh, titles and VERSION")
        o = run("remove", "pocketnative")
        check(o.strip().endswith("DONE") and not os.path.exists(pnd), "remove Pocket Native after fresh install")
        with open(root + "/etc/banana/version", "w") as f:
            f.write("0.5.4.1\n")
        run("refresh")
        o = run("install", "pocketnative")
        check("DONE" not in o, "a BananaOS before 0.6.0 (no setup installer) can't install it: " + o.strip().splitlines()[-1])

        # BananaBrowser (belzerra/BananaBrowser): dual-screen WPE WebKit browser, installed into
        # /data/roms/ports/BananaBrowser (matching its bundled WPE/fontconfig/Mesa paths) with its tile on the Apps
        # shelf, userdata/ kept across updates and removes, and Debian xkb relative symlinks in its zip.
        def add_zip_symlink(zf, name, target):
            zi = zipfile.ZipInfo(name)
            zi.create_system = 3
            zi.external_attr = (0o120777 << 16)
            zf.writestr(zi, target)

        def make_bb_zip(ver, evil_link=False):
            p = os.path.join(t, "dl", "v" + ver, "BananaBrowser-%s-RGDS.zip" % ver)
            os.makedirs(os.path.dirname(p), exist_ok=True)
            with zipfile.ZipFile(p, "w") as zf:
                zf.writestr("BananaBrowser.sh", '#!/bin/sh\nexec "$(dirname "$0")/BananaBrowser/launch.sh" "$@"\n')
                zf.writestr("BananaBrowser/BananaBrowser", "bb-%s\n" % ver)
                zf.writestr("BananaBrowser/launch.sh", "#!/bin/sh\necho bb %s\n" % ver)
                zf.writestr("BananaBrowser/gst-plugin-scanner", "gst\n")
                zf.writestr("BananaBrowser/wpe-exec/WPEWebProcess", "#!/bin/sh\nexec /data/roms/ports/BananaBrowser/wpe-exec/WPEWebProcess.bin\n")
                zf.writestr("BananaBrowser/wpe-exec/WPEWebProcess.bin", "wpe-web\n")
                zf.writestr("BananaBrowser/wpe-exec/WPEGPUProcess", "#!/bin/sh\nexec /data/roms/ports/BananaBrowser/wpe-exec/WPEGPUProcess.bin\n")
                zf.writestr("BananaBrowser/wpe-exec/WPEGPUProcess.bin", "wpe-gpu\n")
                zf.writestr("BananaBrowser/wpe-exec/WPENetworkProcess", "wpe-net\n")
                zf.writestr("BananaBrowser/xkb/rules/base", "xkb-base\n")
                zf.writestr("BananaBrowser/xkb/rules/base.lst", "xkb-base-lst\n")
                zf.writestr("BananaBrowser/xkb/rules/base.xml", "xkb-base-xml\n")
                add_zip_symlink(zf, "BananaBrowser/xkb/rules/xorg", "base")
                add_zip_symlink(zf, "BananaBrowser/xkb/rules/xorg.lst", "base.lst")
                add_zip_symlink(zf, "BananaBrowser/xkb/rules/xorg.xml", "base.xml")
                if evil_link:
                    add_zip_symlink(zf, "BananaBrowser/evil", "../../outside")
                zf.write(os.path.join(HERE, "apps/bananabrowser/icon.png"), "BananaBrowser/icon.png")
            return p

        bb002 = make_bb_zip("0.0.2")
        bb_api = os.path.join(t, "api", "belzerra", "BananaBrowser.json")
        os.makedirs(os.path.dirname(bb_api), exist_ok=True)
        bb_rels = [{"tag_name": "v0.0.2", "body": "BananaBrowser v0.0.2", "assets": [
            {"name": os.path.basename(bb002), "size": os.path.getsize(bb002),
             "digest": "sha256:" + hashlib.sha256(open(bb002, "rb").read()).hexdigest()}]}]
        with open(bb_api, "w") as f:
            json.dump(bb_rels, f)
        with open(root + "/etc/banana/version", "w") as f:
            f.write("0.6.0.2\n")
        env["RNDS_STORE_DEVICE"] = "rgds-plus"
        run("refresh")
        check(row("bananabrowser")[5:8] == ["", "0.0.2", "unsupported"],
              "list: BananaBrowser gated off RG DS Plus until 1 GB hardware validation: %s" % row("bananabrowser")[5:8])

        with open(root + "/etc/banana/version", "w") as f:
            f.write("0.6.0.1\n")
        env["RNDS_STORE_DEVICE"] = "rgds"
        run("refresh")
        check(row("bananabrowser")[5:8] == ["", "0.0.2", "needs-0.6.0.2"],
              "list: BananaBrowser gated on BananaOS 0.6.0.1: %s" % row("bananabrowser")[5:8])
        o = run("install", "bananabrowser")
        check("FAIL Needs BananaOS 0.6.0.2" in o, "BananaOS 0.6.0.1 refused for BananaBrowser: " + o.strip().splitlines()[-1])

        with open(root + "/etc/banana/version", "w") as f:
            f.write("0.6.0.2\n")
        run("refresh")
        check(os.path.exists(root + "/data/store/data/media/bananabrowser/icon.raw")
              and os.path.exists(root + "/data/store/data/media/bananabrowser/shot.raw"),
              "BananaBrowser icon and screenshot decoded for Store UI")
        check(row("bananabrowser")[5:8] == ["", "0.0.2", "install"],
              "list: BananaBrowser 0.0.2 offered on RG DS: %s" % row("bananabrowser")[5:8])
        o = run("install", "bananabrowser")
        check(o.strip().splitlines()[-1] == "DONE 0.0.2", "install BananaBrowser 0.0.2: " + o.strip().splitlines()[-1])
        bbd = root + "/data/roms/ports/BananaBrowser"
        bb_tile = root + "/data/store/tiles/BananaBrowser.sh"
        check(os.path.isfile(bbd + "/BananaBrowser") and open(bbd + "/VERSION").read().strip() == "0.0.2",
              "BananaBrowser 0.0.2 installed in /data/roms/ports/BananaBrowser with VERSION")
        check(all(os.access(os.path.join(bbd, p), os.X_OK) for p in (
            "BananaBrowser", "launch.sh", "gst-plugin-scanner",
            "wpe-exec/WPEWebProcess", "wpe-exec/WPEWebProcess.bin",
            "wpe-exec/WPEGPUProcess", "wpe-exec/WPEGPUProcess.bin",
            "wpe-exec/WPENetworkProcess")),
            "BananaBrowser binaries and WPE helpers are executable")
        check(open(bbd + "/xkb/rules/xorg").read() == "xkb-base\n"
              and open(bbd + "/xkb/rules/xorg.lst").read() == "xkb-base-lst\n"
              and open(bbd + "/xkb/rules/xorg.xml").read() == "xkb-base-xml\n",
              "BananaBrowser xkb relative symlinks extracted cleanly")
        bb_tile_text = open(bb_tile).read() if os.path.exists(bb_tile) else ""
        check("exec " in bb_tile_text and bbd + "/launch.sh" in bb_tile_text,
              "BananaBrowser Apps shelf tile starts launch.sh")
        gl = open(root + "/data/store/tiles/gamelist.xml").read()
        check("<path>./BananaBrowser.sh</path>" in gl
              and "<image>./images/bananabrowser-icon.png</image>" in gl
              and os.path.isfile(root + "/data/store/tiles/images/bananabrowser-icon.png"),
              "BananaBrowser entry and icon in Apps shelf gamelist.xml")

        # User settings, bookmarks and cookies survive update and remove
        os.makedirs(bbd + "/userdata", exist_ok=True)
        with open(bbd + "/userdata/settings.ini", "w") as f:
            f.write("ram_1gb=1\n")
        with open(bbd + "/userdata/bookmarks.json", "w") as f:
            f.write('[{"title":"BananaOS"}]\n')
        with open(bbd + "/userdata/cookies.sqlite", "w") as f:
            f.write("cookie-data\n")

        # Unsafe zip symlink is rejected without disturbing the installed copy
        bb_evil = make_bb_zip("0.0.3", evil_link=True)
        bb_rels.insert(0, {"tag_name": "v0.0.3", "body": "BananaBrowser v0.0.3 bad", "assets": [
            {"name": os.path.basename(bb_evil), "size": os.path.getsize(bb_evil),
             "digest": "sha256:" + hashlib.sha256(open(bb_evil, "rb").read()).hexdigest()}]})
        with open(bb_api, "w") as f:
            json.dump(bb_rels, f)
        run("refresh")
        o = run("update", "bananabrowser")
        check("FAIL Package damaged" in o and open(bbd + "/VERSION").read().strip() == "0.0.2",
              "unsafe zip symlink rejected, keeping 0.0.2 intact: " + o.strip().splitlines()[-1])

        # Valid update 0.0.2 -> 0.0.3 preserves userdata/
        bb003 = make_bb_zip("0.0.3")
        bb_rels[0]["assets"][0]["size"] = os.path.getsize(bb003)
        bb_rels[0]["assets"][0]["digest"] = "sha256:" + hashlib.sha256(open(bb003, "rb").read()).hexdigest()
        with open(bb_api, "w") as f:
            json.dump(bb_rels, f)
        run("refresh")
        check(row("bananabrowser")[5:8] == ["0.0.2", "0.0.3", "update"],
              "list: BananaBrowser 0.0.2 -> 0.0.3 update offered: %s" % row("bananabrowser")[5:8])
        o = run("update", "bananabrowser")
        check(o.strip().splitlines()[-1] == "DONE 0.0.3", "update BananaBrowser 0.0.2 -> 0.0.3: " + o.strip().splitlines()[-1])
        check(open(bbd + "/BananaBrowser").read() == "bb-0.0.3\n"
              and open(bbd + "/VERSION").read().strip() == "0.0.3"
              and open(bbd + "/userdata/settings.ini").read() == "ram_1gb=1\n"
              and open(bbd + "/userdata/bookmarks.json").read() == '[{"title":"BananaOS"}]\n'
              and open(bbd + "/userdata/cookies.sqlite").read() == "cookie-data\n",
              "BananaBrowser updated to 0.0.3 with userdata preserved")

        # Remove leaves userdata/ behind; reinstall on RG DS restores app with userdata intact
        o = run("remove", "bananabrowser")
        check(o.strip().endswith("DONE") and not os.path.exists(bb_tile) and not os.path.exists(bbd + "/BananaBrowser"),
              "remove BananaBrowser: tile and app binaries gone")
        check(open(bbd + "/userdata/settings.ini").read() == "ram_1gb=1\n"
              and open(bbd + "/userdata/bookmarks.json").read() == '[{"title":"BananaOS"}]\n',
              "remove BananaBrowser: userdata preserved")
        env["RNDS_STORE_DEVICE"] = "rgds"
        check(row("bananabrowser")[5:8] == ["", "0.0.3", "install"],
              "list: BananaBrowser 0.0.3 offered on RG DS: %s" % row("bananabrowser")[5:8])
        o = run("install", "bananabrowser")
        check(o.strip().splitlines()[-1] == "DONE 0.0.3"
              and open(bbd + "/userdata/settings.ini").read() == "ram_1gb=1\n",
              "reinstall BananaBrowser on RG DS preserves userdata")
        run("remove", "bananabrowser")

        # Direct extract_zip() adversarial & exFAT fallback tests (POSIX + simulated exFAT EPERM + ENOSPC)
        loader = importlib.machinery.SourceFileLoader("rnds_store_mod", os.path.join(share, "rocknixds-store"))
        spec = importlib.util.spec_from_loader(loader.name, loader)
        smod = importlib.util.module_from_spec(spec)
        loader.exec_module(smod)

        def make_adv_zip(name, entries):
            zp = os.path.join(t, "adv-" + name + ".zip")
            with zipfile.ZipFile(zp, "w") as zf:
                for kind, path, payload in entries:
                    if kind == "file":
                        zi = zipfile.ZipInfo(path)
                        zi.create_system = 3
                        zi.external_attr = (0o100755 << 16) if payload == "EXEC" else (0o100644 << 16)
                        zf.writestr(zi, payload)
                    elif kind == "dir":
                        zi = zipfile.ZipInfo(path if path.endswith("/") else path + "/")
                        zi.create_system = 3
                        zi.external_attr = (0o040755 << 16)
                        zf.writestr(zi, "")
                    elif kind == "link":
                        add_zip_symlink(zf, path, payload)
                    elif kind == "fifo":
                        zi = zipfile.ZipInfo(path)
                        zi.create_system = 3
                        zi.external_attr = (0o010644 << 16)
                        zf.writestr(zi, "")
            return zp

        # Positive: reverse-order chained symlinks + directory symlink containing a file symlink + executable symlink
        pos_zip = make_adv_zip("pos", [
            ("link", "pkg/a/link1", "link2"),
            ("link", "pkg/a/link2", "base"),
            ("link", "pkg/a/dirlink", "realdir"),
            ("link", "pkg/a/via_dir", "dirlink/inner"),
            ("link", "pkg/a/realdir/sublink", "inner"),
            ("link", "pkg/a/runlink", "tool"),
            ("file", "pkg/a/base", "chained-ok\n"),
            ("file", "pkg/a/realdir/inner", "dir-inner-ok\n"),
            ("file", "pkg/a/tool", "EXEC"),
        ])
        for mode_label, sym_err in (("POSIX", None), ("exFAT-EPERM", errno.EPERM)):
            out_dir = os.path.join(t, "adv-out-" + mode_label)
            orig_symlink = os.symlink
            if sym_err is not None:
                def fake_symlink(src, dst, _err=sym_err):
                    raise OSError(_err, "simulated")
                smod.os.symlink = fake_symlink
            try:
                smod.extract_zip(pos_zip, out_dir)
                check(open(out_dir + "/pkg/a/link1").read() == "chained-ok\n"
                      and open(out_dir + "/pkg/a/link2").read() == "chained-ok\n"
                      and open(out_dir + "/pkg/a/dirlink/inner").read() == "dir-inner-ok\n"
                      and open(out_dir + "/pkg/a/dirlink/sublink").read() == "dir-inner-ok\n"
                      and open(out_dir + "/pkg/a/via_dir").read() == "dir-inner-ok\n"
                      and os.access(out_dir + "/pkg/a/runlink", os.X_OK),
                      "extract_zip (%s): chained, dir, nested, and exec symlinks" % mode_label)
            finally:
                smod.os.symlink = orig_symlink

        # ENOSPC on os.symlink must NOT fall back to copying
        enospc_dir = os.path.join(t, "adv-out-enospc")
        orig_symlink = os.symlink
        def fake_enospc(src, dst):
            raise OSError(errno.ENOSPC, "No space left on device")
        smod.os.symlink = fake_enospc
        try:
            enospc_raised = False
            try:
                smod.extract_zip(pos_zip, enospc_dir)
            except OSError as e:
                enospc_raised = (e.errno == errno.ENOSPC)
            check(enospc_raised, "extract_zip: ENOSPC on os.symlink propagates instead of copy fallback")
        finally:
            smod.os.symlink = orig_symlink

        # Negative cases: all must raise Fail("Package damaged") on both POSIX and simulated exFAT
        neg_cases = [
            ("abs-target", [("file", "pkg/a", "x"), ("link", "pkg/l", "/etc/passwd")]),
            ("dotdot-target", [("file", "pkg/a", "x"), ("link", "pkg/l", "../../outside")]),
            ("backslash-target", [("file", "pkg/a", "x"), ("link", "pkg/l", r"sub\a")]),
            ("nul-target", [("file", "pkg/a", "x"), ("link", "pkg/l", "a\x00")]),
            ("norm-bypass", [("dir", "pkg/real", ""), ("link", "pkg/./sub", "real"), ("file", "pkg/sub/pwned", "x")]),
            ("dot-link-name", [("file", "pkg/a", "x"), ("link", ".", "pkg")]),
            ("cycle-2", [("link", "pkg/l1", "l2"), ("link", "pkg/l2", "l1")]),
            ("self-loop", [("link", "pkg/self", "self")]),
            ("dangling", [("link", "pkg/dead", "missing")]),
            ("ancestor-dot", [("file", "pkg/a/f", "x"), ("link", "pkg/a/loop", ".")]),
            ("collide-file", [("file", "pkg/x", "x"), ("link", "pkg/x", "y"), ("file", "pkg/y", "y")]),
            ("fifo-mode", [("fifo", "pkg/pipe", "")]),
            ("oversized-link", [("file", "pkg/a", "x"), ("link", "pkg/big", "a" * 5000)]),
        ]
        for cname, entries in neg_cases:
            nz = make_adv_zip("neg-" + cname, entries)
            for mode_label, sym_err in (("POSIX", None), ("exFAT-EPERM", errno.EPERM)):
                out_dir = os.path.join(t, "adv-neg-%s-%s" % (cname, mode_label))
                orig_symlink = os.symlink
                if sym_err is not None:
                    def fake_symlink(src, dst, _err=sym_err):
                        raise OSError(_err, "simulated")
                    smod.os.symlink = fake_symlink
                try:
                    rejected = False
                    try:
                        smod.extract_zip(nz, out_dir)
                    except smod.Fail as e:
                        rejected = (str(e) == "Package damaged")
                    check(rejected, "extract_zip (%s) rejects %s" % (mode_label, cname))
                finally:
                    smod.os.symlink = orig_symlink

        # Decompression bomb & exFAT nested directory-symlink expansion bomb respect byte/file budgets
        bomb_zip = make_adv_zip("bomb", [("file", "pkg/big", "A" * 4096)])
        orig_max_bytes = smod._ZIP_MAX_BYTES
        smod._ZIP_MAX_BYTES = 1024
        try:
            bomb_rej = False
            try:
                smod.extract_zip(bomb_zip, os.path.join(t, "adv-bomb"))
            except smod.Fail as e:
                bomb_rej = (str(e) == "Package damaged")
            check(bomb_rej, "extract_zip rejects decompression bomb exceeding byte budget")
        finally:
            smod._ZIP_MAX_BYTES = orig_max_bytes

        dir_bomb_zip = make_adv_zip("dir-bomb", [
            ("file", "pkg/d/f", "B" * 600),
            ("link", "pkg/l1", "d"),
            ("link", "pkg/l2", "d"),
        ])
        smod._ZIP_MAX_BYTES = 1500
        orig_symlink = os.symlink
        def fake_eperm_bomb(src, dst):
            raise OSError(errno.EPERM, "simulated exFAT")
        smod.os.symlink = fake_eperm_bomb
        try:
            dbomb_rej = False
            try:
                smod.extract_zip(dir_bomb_zip, os.path.join(t, "adv-dir-bomb"))
            except smod.Fail as e:
                dbomb_rej = (str(e) == "Package damaged")
            check(dbomb_rej, "extract_zip (exFAT-EPERM) rejects directory-symlink expansion bomb")
        finally:
            smod.os.symlink = orig_symlink
            smod._ZIP_MAX_BYTES = orig_max_bytes

        # Empty-directory nested symlink expansion bomb on exFAT respects file/dir count budget
        empty_dir_entries = [("dir", "pkg/d0/d1/d2/d3/d4/d5/", "")]
        for lvl in range(5):
            base = "pkg/" + "/".join("d%d" % i for i in range(lvl + 1))
            for k in range(3):
                empty_dir_entries.append(("link", "%s/c%d" % (base, k), "d%d" % (lvl + 1)))
        empty_bomb_zip = make_adv_zip("empty-dir-bomb", empty_dir_entries)
        orig_max_files = smod._ZIP_MAX_FILES
        smod._ZIP_MAX_FILES = 50
        smod.os.symlink = fake_eperm_bomb
        try:
            ebomb_rej = False
            try:
                smod.extract_zip(empty_bomb_zip, os.path.join(t, "adv-empty-dir-bomb"))
            except smod.Fail as e:
                ebomb_rej = (str(e) == "Package damaged")
            check(ebomb_rej, "extract_zip (exFAT-EPERM) rejects empty-directory symlink expansion bomb")
        finally:
            smod.os.symlink = orig_symlink
            smod._ZIP_MAX_FILES = orig_max_files

        # Pre-existing escaping symlink in destination directory is rejected without creating nested dirs outside
        pre_dir = os.path.join(t, "adv-preexist")
        outside_dir = os.path.join(t, "adv-outside")
        os.makedirs(pre_dir, exist_ok=True)
        os.makedirs(outside_dir, exist_ok=True)
        os.symlink(outside_dir, os.path.join(pre_dir, "pkg"))
        pre_zip = make_adv_zip("preexist", [("file", "pkg/created_outside/pwned", "nope")])
        pre_rej = False
        try:
            smod.extract_zip(pre_zip, pre_dir)
        except smod.Fail as e:
            pre_rej = (str(e) == "Package damaged")
        check(pre_rej and not os.path.exists(os.path.join(outside_dir, "created_outside")),
              "extract_zip rejects pre-existing escaping symlink without creating directories outside destination")

        # the Store's own tile and the Apps shelf are never taken off the menu, whatever a catalog says
        cat = json.load(open(os.path.join(share, "catalog.json")))
        cat["apps"].append({"id": "shelf", "name": "Apps", "builtin": {"system": "storeapps"}})
        with open(os.path.join(share, "catalog.json"), "w") as f:
            json.dump(cat, f)
        run("refresh")
        run("remove", "shelf")
        check("storeapps" not in open(hidden).read().lower(), "a builtin entry for the Apps shelf can't hide it")
        # no network at all: OFFLINE, and what it knew is kept
        env["RNDS_STORE_API"] = "file://" + t + "/nowhere/{repo}.json"
        o = run("refresh")
        check(o.strip() == "OFFLINE", "refresh with no network: " + o.strip())
        print("banana store: " + ("OK" if not fails else "%d FAILED" % len(fails)))
        return 1 if fails else 0
    finally:
        shutil.rmtree(t, ignore_errors=True)


if __name__ == "__main__":
    sys.exit(main(*sys.argv[1:]))
