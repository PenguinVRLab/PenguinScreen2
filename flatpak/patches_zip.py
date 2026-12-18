#!/usr/bin/env python3
"""patches_zip.py: make resources/patches.zip from PCSX2's community patches at one pinned commit.

PCSX2 publishes its patches archive only as a rolling release (tag "latest"), deleted and re-created on every push to
its patches repository, so a download link for it changes content without notice. This build pins the repository's
COMMIT instead: patches-pin.json (beside this script) is a flatpak-builder "archive" source of that commit's tarball,
sha256-checked, and this script zips the tarball's patches/ folder the way the release archive holds it (every file at
the top level of the zip, under its own name).

The zip is made the same way on every host, so it has one sha256 (the pin's "x-patches-zip-sha256"):
  - members sorted by name, regular files only (a link or any other kind is refused);
  - STORED (no compression: compressed output depends on the zlib build; the packages around it compress anyway);
  - every time stamp 1980-01-01 00:00:00, mode 0644, made-by Unix.

  patches_zip.py pack (--tree DIR | --tarball FILE) --out ZIP [--pin PIN]
        DIR holds patches/ (the extracted tarball); FILE is the tarball itself. With --pin, the tarball's sha256 must
        be the pin's and the zip's sha256 must be the pin's x-patches-zip-sha256, or nothing is left at ZIP (exit 1).
  patches_zip.py check --pin PIN ZIP [--notice FILE]
        ZIP is the pinned zip (exit 0) or not (exit 1); with --notice, FILE must name the zip's sha256.
  patches_zip.py want --pin PIN            print the pinned zip's sha256
  patches_zip.py --self-test               offline; RED under PATCHES_ZIP_SABOTAGE=mtime|order|anykind

Exit: 0 ok; 1 not the pinned bytes; 2 usage or a malformed pin. Every verdict line starts "PATCHES-ZIP ".
"""
import argparse
import hashlib
import json
import os
import re
import stat
import sys
import tarfile
import tempfile
import zipfile

HEX64 = re.compile(r"^[0-9a-f]{64}$")
FIXED_TIME = (1980, 1, 1, 0, 0, 0)
SABOTAGE = os.environ.get("PATCHES_ZIP_SABOTAGE", "")


def say(msg):
    print("PATCHES-ZIP " + msg, flush=True)


class Refused(Exception):
    """Not the pinned bytes, or an input this script will not pack (exit 1)."""


class Usage(Exception):
    """A malformed pin or arguments (exit 2)."""


def sha256_file(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for b in iter(lambda: f.read(1 << 20), b""):
            h.update(b)
    return h.hexdigest()


def load_pin(path):
    try:
        doc = json.load(open(path, encoding="utf-8"))
        e = doc[0]
    except Exception as ex:
        raise Usage("cannot read pin %s: %s" % (path, ex))
    src, zsha = e.get("sha256", ""), e.get("x-patches-zip-sha256", "")
    if e.get("type") != "archive" or not HEX64.match(src) or not HEX64.match(zsha):
        raise Usage("pin %s: want an archive entry with sha256 and x-patches-zip-sha256 (64 lowercase hex each)" % path)
    return {"tarball_sha256": src, "zip_sha256": zsha, "url": e.get("url", "")}


def files_from_tree(root):
    """(name, bytes, mtime) for every file under ROOT/patches, names relative to patches/ with '/'."""
    base = os.path.join(root, "patches")
    if not os.path.isdir(base):
        raise Refused("%s has no patches/ folder" % root)
    out = []
    for d, dirs, files in os.walk(base):
        for n in dirs:
            if os.path.islink(os.path.join(d, n)):
                raise Refused("a link in patches/: %s" % os.path.relpath(os.path.join(d, n), base))
        for n in files:
            p = os.path.join(d, n)
            st = os.lstat(p)
            if not stat.S_ISREG(st.st_mode) and SABOTAGE != "anykind":
                raise Refused("not a regular file in patches/: %s" % os.path.relpath(p, base))
            with open(p, "rb") as f:
                out.append((os.path.relpath(p, base).replace(os.sep, "/"), f.read(), st.st_mtime))
    return out


def files_from_tarball(path):
    """(name, bytes, mtime) for every file under <top>/patches/ in the tarball."""
    out = []
    with tarfile.open(path, "r:*") as t:
        for m in t.getmembers():
            parts = m.name.split("/", 2)
            if len(parts) < 3 or parts[1] != "patches" or not parts[2]:
                continue
            if m.isdir():
                continue
            if not m.isfile() and SABOTAGE != "anykind":
                raise Refused("not a regular file in patches/: %s" % parts[2])
            f = t.extractfile(m)
            out.append((parts[2].rstrip("/"), f.read() if f else b"", m.mtime))
    return out


def write_zip(files, out):
    if not files:
        raise Refused("patches/ holds no files")
    names = [n for n, _, _ in files]
    if len(set(names)) != len(names):
        raise Refused("a name appears twice in patches/")
    if SABOTAGE != "order":
        files = sorted(files, key=lambda x: x[0].encode("utf-8"))
    d = os.path.dirname(os.path.abspath(out))
    os.makedirs(d, exist_ok=True)
    fd, tmp = tempfile.mkstemp(prefix=".patches-zip-", dir=d)
    os.close(fd)
    try:
        with zipfile.ZipFile(tmp, "w", zipfile.ZIP_STORED) as z:
            for name, data, mtime in files:
                when = FIXED_TIME
                if SABOTAGE == "mtime":
                    import time
                    when = time.localtime(max(mtime, 315532800))[:6]
                zi = zipfile.ZipInfo(name, date_time=when)
                zi.compress_type = zipfile.ZIP_STORED
                zi.create_system = 3
                zi.external_attr = 0o100644 << 16
                z.writestr(zi, data)
        os.chmod(tmp, 0o644)   # mkstemp makes 0600; an installed copy must be readable by everyone
        os.replace(tmp, out)
    finally:
        if os.path.exists(tmp):
            os.unlink(tmp)
    return len(files)


def cmd_pack(a):
    pin = load_pin(a.pin) if a.pin else None
    if a.tarball:
        if pin:
            got = sha256_file(a.tarball)
            if got != pin["tarball_sha256"]:
                raise Refused("the tarball %s has sha256 %s, not the pinned %s" % (a.tarball, got, pin["tarball_sha256"]))
        files = files_from_tarball(a.tarball)
        src = a.tarball
    else:
        files = files_from_tree(a.tree)
        src = a.tree
    n = write_zip(files, a.out)
    got = sha256_file(a.out)
    if pin and got != pin["zip_sha256"]:
        os.unlink(a.out)
        raise Refused("packed %d files from %s: sha256 %s, not the pinned %s; removed %s"
                      % (n, src, got, pin["zip_sha256"], a.out))
    say("packed %d files from %s -> %s sha256 %s%s" % (n, src, a.out, got, " (the pinned one)" if pin else ""))


def cmd_check(a):
    pin = load_pin(a.pin)
    if not os.path.isfile(a.zip):
        raise Refused("%s is missing" % a.zip)
    got = sha256_file(a.zip)
    if got != pin["zip_sha256"]:
        raise Refused("%s has sha256 %s, not the pinned %s" % (a.zip, got, pin["zip_sha256"]))
    if a.notice:
        if not os.path.isfile(a.notice) or got not in open(a.notice, encoding="utf-8", errors="replace").read():
            raise Refused("the notice %s is missing or does not name sha256 %s" % (a.notice, got))
    say("OK %s is the pinned zip %s%s" % (a.zip, got, ", its notice names it" if a.notice else ""))


def cmd_want(a):
    print(load_pin(a.pin)["zip_sha256"])


def self_test():
    rc, n = 0, 0

    def check(what, ok):
        nonlocal rc, n
        n += 1
        print("%s self-test %d: %s" % ("ok  " if ok else "FAIL", n, what))
        if not ok:
            rc = 1

    def run(argv):
        try:
            main(argv)
            return 0
        except SystemExit as e:
            return e.code if isinstance(e.code, int) else 1

    with tempfile.TemporaryDirectory() as t:
        tree = os.path.join(t, "pcsx2_patches-abc")
        os.makedirs(os.path.join(tree, "patches"))
        payload = {"B.pnach": b"bbb\n", "a.pnach": b"aaa\n", "C_1.pnach": b"x" * 5000}
        for i, (k, v) in enumerate(payload.items()):
            p = os.path.join(tree, "patches", k)
            open(p, "wb").write(v)
            os.utime(p, (1700000000 + i * 1000, 1700000000 + i * 1000))
        open(os.path.join(tree, "README.md"), "w").write("not packed\n")
        tgz = os.path.join(t, "src.tar.gz")
        with tarfile.open(tgz, "w:gz") as tf:
            tf.add(tree, arcname="pcsx2_patches-abc")
        z1, z2, z3 = (os.path.join(t, x) for x in ("tree.zip", "tar.zip", "again.zip"))
        check("pack --tree exits 0", run(["pack", "--tree", tree, "--out", z1]) == 0)
        check("pack --tarball exits 0", run(["pack", "--tarball", tgz, "--out", z2]) == 0)
        check("the tree and the tarball give the same bytes", sha256_file(z1) == sha256_file(z2))
        # other mtimes, other creation order: the same bytes
        for i, k in enumerate(sorted(payload, reverse=True)):
            p = os.path.join(tree, "patches", k)
            os.unlink(p)
            open(p, "wb").write(payload[k])
            os.utime(p, (1600000000 - i * 77, 1600000000 - i * 77))
        run(["pack", "--tree", tree, "--out", z3])
        check("other file times and creation order give the same bytes", sha256_file(z3) == sha256_file(z1))
        # the same files handed over in two opposite orders: the same bytes (the directory order cannot hide it)
        listed = files_from_tree(tree)
        zr, zf_ = os.path.join(t, "rev.zip"), os.path.join(t, "fwd.zip")
        write_zip(sorted(listed, key=lambda x: x[0].encode(), reverse=True), zr)
        write_zip(sorted(listed, key=lambda x: x[0].encode()), zf_)
        check("files handed over in opposite orders give the same bytes", sha256_file(zr) == sha256_file(zf_))
        zf = zipfile.ZipFile(z1)
        infos = zf.infolist()
        check("only patches/ is packed, at the zip's top level", sorted(i.filename for i in infos) == sorted(payload))
        check("members are sorted by name", [i.filename for i in infos] == sorted(payload, key=lambda s: s.encode()))
        check("STORED, 1980-01-01, mode 0644", all(i.compress_type == zipfile.ZIP_STORED and i.date_time == FIXED_TIME
                                                    and (i.external_attr >> 16) == 0o100644 for i in infos))
        check("the bytes are the files'", all(zf.read(k) == v for k, v in payload.items()))
        check("the zip file itself is mode 0644", stat.S_IMODE(os.stat(z1).st_mode) == 0o644)
        # the pin: right bytes pass, wrong ones are refused and leave nothing
        tsha, zsha = sha256_file(tgz), sha256_file(z1)
        pin = os.path.join(t, "pin.json")
        json.dump([{"type": "archive", "url": "https://example.invalid/x", "sha256": tsha, "dest": "d",
                    "x-patches-zip-sha256": zsha}], open(pin, "w"))
        z4 = os.path.join(t, "pinned.zip")
        check("pack --tarball --pin: the pinned bytes pass", run(["pack", "--tarball", tgz, "--out", z4, "--pin", pin]) == 0)
        check("pack --tree --pin: the pinned bytes pass", run(["pack", "--tree", tree, "--out", z4, "--pin", pin]) == 0)
        bad = os.path.join(t, "badpin.json")
        json.dump([{"type": "archive", "url": "u", "sha256": tsha, "dest": "d", "x-patches-zip-sha256": "0" * 64}],
                  open(bad, "w"))
        z5 = os.path.join(t, "refused.zip")
        check("a zip that is not the pinned one: exit 1, nothing left at --out",
              run(["pack", "--tree", tree, "--out", z5, "--pin", bad]) == 1 and not os.path.exists(z5))
        badt = os.path.join(t, "badtar.json")
        json.dump([{"type": "archive", "url": "u", "sha256": "1" * 64, "dest": "d", "x-patches-zip-sha256": zsha}],
                  open(badt, "w"))
        check("a tarball that is not the pinned one: exit 1, nothing written",
              run(["pack", "--tarball", tgz, "--out", z5, "--pin", badt]) == 1 and not os.path.exists(z5))
        check("check: the pinned zip passes", run(["check", "--pin", pin, z1]) == 0)
        open(os.path.join(t, "n.txt"), "w").write("sha256 %s\n" % zsha)
        open(os.path.join(t, "n2.txt"), "w").write("sha256 %s\n" % tsha)
        check("check --notice: a notice naming the zip passes",
              run(["check", "--pin", pin, z1, "--notice", os.path.join(t, "n.txt")]) == 0)
        check("check --notice: a notice naming only the tarball is refused",
              run(["check", "--pin", pin, z1, "--notice", os.path.join(t, "n2.txt")]) == 1)
        open(os.path.join(t, "other.zip"), "wb").write(b"PK")
        check("check: another file is refused", run(["check", "--pin", pin, os.path.join(t, "other.zip")]) == 1)
        old = os.path.join(t, "old.json")
        json.dump([{"type": "file", "url": "u", "sha256": tsha, "dest": "d"}], open(old, "w"))
        check("a pin without x-patches-zip-sha256 is a usage error (exit 2)", run(["check", "--pin", old, z1]) == 2)
        os.symlink("a.pnach", os.path.join(tree, "patches", "link.pnach"))
        check("a link in patches/ is refused", run(["pack", "--tree", tree, "--out", z5]) == 1 and not os.path.exists(z5))
    print("self-test: %d checks, %s" % (n, "all ok" if rc == 0 else "FAILED"))
    return rc


def main(argv=None):
    p = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    p.add_argument("--self-test", action="store_true")
    sub = p.add_subparsers(dest="cmd")
    pk = sub.add_parser("pack")
    g = pk.add_mutually_exclusive_group(required=True)
    g.add_argument("--tree")
    g.add_argument("--tarball")
    pk.add_argument("--out", required=True)
    pk.add_argument("--pin")
    ck = sub.add_parser("check")
    ck.add_argument("--pin", required=True)
    ck.add_argument("zip")
    ck.add_argument("--notice")
    wt = sub.add_parser("want")
    wt.add_argument("--pin", required=True)
    a = p.parse_args(argv)
    if a.self_test:
        sys.exit(self_test())
    fn = {"pack": cmd_pack, "check": cmd_check, "want": cmd_want}.get(a.cmd)
    if fn is None:
        p.print_usage()
        sys.exit(2)
    try:
        fn(a)
    except Usage as e:
        say("USAGE " + str(e))
        sys.exit(2)
    except Refused as e:
        say("REFUSED " + str(e))
        sys.exit(1)
    sys.exit(0)


if __name__ == "__main__":
    main()
