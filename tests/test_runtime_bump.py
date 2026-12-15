# SPDX-License-Identifier: GPL-3.0-or-later
"""runtime_build.py bump and pin (scripts/runtime_release.py, docs/RUNTIME_BUILD.md "Wydanie runtime: bump i pin"): the
next release in the prospero-win lock and its pins from the builds, on a temporary copy of the lock and of patches/
(the tree's lock is only read). The lock's own format is kept byte for byte; inconsistent input is refused."""
from __future__ import annotations

import contextlib
import copy
import hashlib
import io
import json
import shutil
import sys
import tempfile
import unittest
import zipfile
from pathlib import Path
from unittest import mock

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "scripts"))
sys.path.insert(0, str(ROOT / "docker/runtime"))
import runtime_build as rb  # noqa: E402
import runtime_manifest as rm  # noqa: E402
import runtime_release as rr  # noqa: E402

CAPS = rm.CAPABILITIES
OWN = "sysophelper <sysophelper@gmail.com>"


def patch_text(subject: str, author: str = OWN, path: str = "native/pw_rehearsal.txt") -> str:
    return (f"From 0000000000000000000000000000000000000000 Mon Sep 17 00:00:00 2001\nFrom: {author}\n"
            f"Date: Mon, 16 Nov 2026 20:00:00 +0100\nSubject: [PATCH] ps5steam: {subject}\n continued\n\nbody\n---\n"
            f"diff --git a/{path} b/{path}\nnew file mode 100644\n--- /dev/null\n+++ b/{path}\n@@ -0,0 +1 @@\n+1\n")


def sha(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


class Release(unittest.TestCase):
    def setUp(self):
        self.tmp = Path(tempfile.mkdtemp())
        self.addCleanup(shutil.rmtree, self.tmp)
        self.lock = self.tmp / "UPSTREAM.json"
        shutil.copyfile(rb.PW_LOCK, self.lock)
        self.patches = self.tmp / "patches"
        self.patches.mkdir()
        for path in rb.PATCH_DIR.glob("*.patch"):
            (self.patches / path.name).symlink_to(path)
        self.doc, self.text, self.ascii = rr.load(self.lock)
        self.old = self.doc["fork"]["runtime_version"]
        self.new = rr.next_version(self.old)
        self.out = self.tmp / "out"
        self.last = max(p["file"] for p in self.doc["fork"]["patches"])
        self.n = int(self.last[:4])
        if self.from_pinned:
            self.stand_in_pins()

    # Bump and Pin start from a pinned release. The tree's lock may be a release on its way - bumped, its builds not pinned
    # yet (0.2.0-ps5steam.37 between task T4 and the integration's pin): then stand-in builds pin it on the copy, the
    # tree's lock untouched, so these tests check bump and pin as they would after that pin. Any other problem stays.
    from_pinned = False

    def stand_in_pins(self):
        found = rr.problems(self.doc, self.patches, CAPS, pinned=True)
        if not found or not all("is not pinned yet: runtime_build.py pin first" in p for p in found):
            return
        self.builds(self.old, eboot=b"stand-in title of the release on its way")
        rc, _, err = self.cli("pin", "--derivation", "stand-in", "--changed", "stand-in", "--date", "2026-11-17")
        self.assertEqual(rc, 0, err)
        shutil.rmtree(self.out)
        self.doc, self.text, self.ascii = rr.load(self.lock)
        self.assertEqual(rr.problems(self.doc, self.patches, CAPS, pinned=True), [])

    def add_patch(self, number: int, subject: str, **kw) -> Path:
        path = self.patches / f"{number:04d}-ps5steam-{subject.replace(' ', '-')}.patch"
        path.write_text(patch_text(subject, **kw))
        return path

    def cli(self, *args: str) -> tuple[int, str, str]:
        out, err = io.StringIO(), io.StringIO()
        extra = ["--lock", str(self.lock), "--patches", str(self.patches)] + (["--out", str(self.out)] if args[0] in ("pin", "unpin") else [])
        # test_runtime_build silences rb.say for the whole run; the summary line is read here.
        with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err), \
                mock.patch.object(rb, "say", lambda message: print(f"runtime_build: {message}")):
            rc = rb.main([*args, *extra])
        return rc, out.getvalue(), err.getvalue()

    def builds(self, version: str, eboot: bytes = b"eboot", build_id: str = "ab" * 20, patches: int | None = None,
               template_version: str | None = None, loader: bytes | None = b"\x7fELF loader"):
        title = self.out / "title-build/title"
        title.mkdir(parents=True, exist_ok=True)
        (title / "eboot.bin").write_bytes(eboot)
        if loader is not None:                                                     # pw_child.elf (C39, child_processes)
            (title / "pw_child.elf").write_bytes(loader)
        elif (title / "pw_child.elf").exists():
            (title / "pw_child.elf").unlink()
        (title / "build_id.txt").write_text(build_id + "\n")
        count = patches if patches is not None else len(rr.load(self.lock)[0]["fork"]["patches"])
        (title / "patches.txt").write_text("".join([f"{build_id} head\n"] + ["cd" * 20 + " older\n"] * (count - 1)))
        tb = self.out / "template-build"
        tb.mkdir(parents=True, exist_ok=True)
        base = f"{rm.zip_root(version)}runtime/template/{version}/"            # ps5pcgl/ from 0.2.0-ps5pcgl.37
        meta = {"version": template_version or version, "files": [{"path": "a.txt", "sha256": sha(b"a"), "size": 1, "exec": False},
                                                                 {"path": "b/c.dll", "sha256": sha(b"c"), "size": 1, "exec": False}]}
        def member(name: str) -> zipfile.ZipInfo:
            # A fixed time: writestr(str) stamps the current time, so two builds() a second apart gave two template
            # digests and a pinned template "moved" (test_pin_refusals failed now and then).
            info = zipfile.ZipInfo(base + name, date_time=(2026, 11, 17, 0, 0, 0))
            info.external_attr = 0o600 << 16
            return info
        with zipfile.ZipFile(tb / rm.template_zip_name(version), "w") as z:
            z.writestr(member("a.txt"), b"a")
            z.writestr(member("b/c.dll"), b"c")
            z.writestr(member("template.json"), json.dumps(meta))
        return tb / rm.template_zip_name(version)


class Format(Release):
    def test_round_trip_is_byte_identical(self):
        self.assertEqual(rr.dumps(self.doc, self.ascii), self.text)
        self.assertEqual(rb.PW_LOCK.read_text(encoding="utf-8"), self.text)
        self.assertTrue(self.text.endswith("}\n") and not self.text.endswith("\n\n"))
        self.assertEqual(list(json.loads(self.text)), list(self.doc))               # key order

    def test_other_formats_refused(self):
        for text in (json.dumps(self.doc, indent=4) + "\n", json.dumps(self.doc, indent=2), self.text.replace('": ', '":  ', 1)):
            self.lock.write_text(text)
            with self.assertRaises(rr.ReleaseError):
                rr.load(self.lock)
        rc, _, err = self.cli("bump", "--dry-run")
        self.assertEqual(rc, 1); self.assertIn("not in the lock's format", err)

    def test_non_ascii_kept_as_written(self):
        doc = copy.deepcopy(self.doc)
        doc["fork"]["not_carried"]["test"] = "zażółć"
        for ensure_ascii in (True, False):
            self.lock.write_text(rr.dumps(doc, ensure_ascii), encoding="utf-8")
            loaded, text, flag = rr.load(self.lock)
            self.assertEqual((rr.dumps(loaded, flag), flag), (text, ensure_ascii))

    def test_tree_lock_pinned_or_explicitly_pending(self):
        """The tree's lock is a pinned release, or one on its way whose only problems are its pins not written yet (all of
        title, build id, template and loader empty together); nothing else may be wrong in either state."""
        found = rr.problems(self.doc, self.patches, CAPS, pinned=True)
        self.assertTrue(all("is not pinned yet: runtime_build.py pin first" in p for p in found), found)
        if found:
            fork, template = self.doc["fork"], self.doc["build"]["template"]
            self.assertEqual((fork["eboot_sha256"], fork["eboot_build_id"], template["zip_sha256"]), ("", "", ""))
            self.assertIn(fork.get("child_loader_sha256"), ("", None))
            self.assertEqual(rr.problems(self.doc, self.patches, CAPS, pinned=False), [])

    def test_versions(self):
        # docs/REBRAND.md: a new release is always of the new family; both families are one numbered series.
        self.assertEqual(rr.next_version("0.2.0-ps5steam.9"), "0.2.0-ps5pcgl.10")
        self.assertEqual(rr.next_version("0.2.0-ps5steam.36"), "0.2.0-ps5pcgl.37")
        self.assertEqual(rr.next_version("0.2.0-ps5pcgl.37"), "0.2.0-ps5pcgl.38")
        self.assertEqual(rr.version_number("0.2.0-ps5steam.36")[0], rr.version_number("0.2.0-ps5pcgl.37")[0])
        self.assertLess(rr.version_number("0.2.0-ps5steam.36"), rr.version_number("0.2.0-ps5pcgl.37"))
        self.assertLess(rm.version_key("0.2.0-ps5pcgl.37"), rm.version_key("0.2.0-ps5pcgl.100"))
        self.assertEqual(sorted(["0.2.0-ps5pcgl.38", "0.2.0-ps5steam.36", "0.2.0-ps5pcgl.37", "0.2.0-ps5steam.4"],
                                key=rm.version_key), ["0.2.0-ps5steam.4", "0.2.0-ps5steam.36", "0.2.0-ps5pcgl.37", "0.2.0-ps5pcgl.38"])
        for bad in ("0.2.0", "0.2.0-ps5steam.", "0.2.0-ps5steam.0", "0.2.0-ps5steam.x", "0.2.0-ps5pcgl.", "0.2.0-ps5pcgl.0",
                    "0.2.0-ps5pcglx.3", "0.2.0-pcgl.3"):
            with self.assertRaises(rr.ReleaseError):
                rr.next_version(bad)

    def test_family_names(self):
        self.assertEqual([rm.runtime_family(v) for v in ("0.2.0-ps5steam.36", "0.2.0-ps5pcgl.37", "0.2.0", "x-ps5pcgl.0")],
                         ["ps5steam", "ps5pcgl", "ps5steam", "ps5steam"])
        self.assertEqual(rm.manifest_name("0.2.0-ps5pcgl.37"), "ps5pcgl-runtime.json")
        self.assertEqual(rm.manifest_name("0.2.0-ps5steam.36"), "ps5steam-runtime.json")
        self.assertEqual(rm.manifest_name("0.2.0"), "ps5steam-runtime.json")                  # PPSA99995's upstream package
        self.assertEqual(rm.template_zip_name("0.2.0-ps5pcgl.37"), "ps5pcgl-template-0.2.0-ps5pcgl.37.zip")
        self.assertEqual(rm.template_zip_name("0.2.0-ps5steam.1"), "ps5steam-template-0.2.0-ps5steam.1.zip")
        self.assertEqual(rb.template_base("0.2.0-ps5pcgl.37"), "ps5pcgl/runtime/template/0.2.0-ps5pcgl.37/")
        self.assertEqual(rb.template_base("0.2.0-ps5steam.36"), "ps5steam/runtime/template/0.2.0-ps5steam.36/")
        self.assertEqual(rm.MANIFEST_NAMES, ("ps5pcgl-runtime.json", "ps5steam-runtime.json"))
        self.assertIn("ps5pcgl/", rm.ZIP_ROOTS); self.assertIn("ps5steam/", rm.ZIP_ROOTS)

    def test_no_old_family_after_the_new(self):
        doc = copy.deepcopy(self.doc)
        f = doc["fork"]
        f["previous_runtime_versions"] = ["0.2.0-ps5steam.35", "0.2.0-ps5pcgl.36"]
        f["runtime_version"] = "0.2.0-ps5steam.37"
        f["previous"] = {}
        doc["build"]["template"]["previous_zip_sha256"] = {}
        self.assertIn("follows a ps5pcgl one", "; ".join(rr.problems(doc, self.patches, CAPS, pinned=False)))


class Bump(Release):
    from_pinned = True

    def test_title_only_bump(self):
        self.add_patch(self.n + 1, "a title change")
        rc, out, err = self.cli("bump")
        self.assertEqual(rc, 0, err)
        doc, text, _ = rr.load(self.lock)                                          # still the lock's format
        fork, old_fork, template = doc["fork"], self.doc["fork"], doc["build"]["template"]
        self.assertEqual(fork["runtime_version"], self.new)
        self.assertEqual(fork["previous_runtime_versions"], old_fork["previous_runtime_versions"] + [self.old])
        self.assertEqual(fork["previous"][self.old], {"eboot_sha256": old_fork["eboot_sha256"], "eboot_build_id": old_fork["eboot_build_id"],
                                                      **({"child_loader_sha256": old_fork["child_loader_sha256"]}
                                                         if "child_loader_sha256" in old_fork else {})})   # C39: pw_child.elf with it
        self.assertEqual(list(fork["previous"])[-1], self.old)
        self.assertEqual((fork["eboot_sha256"], fork["eboot_build_id"], template["zip_sha256"]), ("", "", ""))
        self.assertEqual(fork.get("child_loader_sha256"), "" if "child_loader_sha256" in old_fork else None)
        self.assertEqual(template["previous_zip_sha256"][self.old], self.doc["build"]["template"]["zip_sha256"])
        entry = fork["patches"][-1]
        self.assertEqual(entry, {"file": f"{self.n + 1:04d}-ps5steam-a-title-change.patch",
                                 "sha256": rr.sha256_file(self.patches / entry["file"]),
                                 "origin": "PS5 PC Game Launcher (sysophelper), LGPL-2.1-or-later: a title change continued",
                                 "capabilities": []})
        self.assertEqual(fork["patches"][:-1], old_fork["patches"])
        self.assertEqual(fork["capabilities"], old_fork["capabilities"])
        # Nothing else moves: the same document but for the release's keys.
        rest, before = copy.deepcopy(doc), copy.deepcopy(self.doc)
        for d in (rest, before):
            for key in ("runtime_version", "previous_runtime_versions", "previous", "eboot_sha256", "eboot_build_id", "patches",
                        "child_loader_sha256"):
                d["fork"].pop(key, None)
            for key in ("zip_sha256", "previous_zip_sha256"):
                d["build"]["template"].pop(key)
        self.assertEqual(rest, before)
        changed = [l for l in rr.diff(self.text, text, "x").splitlines() if l[:1] in "+-" and l[:3] not in ("+++", "---")]
        self.assertLess(len(changed), 30)
        self.assertIn(self.new, out + err)

    def test_dry_run_writes_nothing(self):
        rc, out, _ = self.cli("bump", "--dry-run")
        self.assertEqual(rc, 0)
        self.assertEqual(self.lock.read_text(), self.text)
        self.assertIn(f'-    "runtime_version": "{self.old}",', out)
        self.assertIn(f'+    "runtime_version": "{self.new}",', out)

    def test_folded_mime_subject_becomes_unicode_in_the_lock(self):
        patch = self.patches / f"{self.n + 1:04d}-polish-subject.patch"
        subject = ("[PATCH 12/12] =?UTF-8?q?ps5steam:_=C4=84?=\n"
                   "\t=?UTF-8?B?xJg=?=\n"
                   " =?ISO-8859-2?B?IHphv/Oz5g==?=")
        patch.write_text(patch_text("placeholder").replace("[PATCH] ps5steam: placeholder", subject), encoding="ascii")

        rc, _, err = self.cli("bump")
        self.assertEqual(rc, 0, err)
        entry = rr.load(self.lock)[0]["fork"]["patches"][-1]
        self.assertEqual(entry["origin"], "PS5 PC Game Launcher (sysophelper), LGPL-2.1-or-later: ĄĘ zażółć continued")

    def test_explicit_version_and_capabilities(self):
        self.add_patch(self.n + 1, "one")
        self.add_patch(self.n + 2, "two", author="Someone Else <someone@example.org>")
        free = [c for c in CAPS if c not in self.doc["fork"]["capabilities"]]
        self.assertTrue(free, "every capability is taken")
        base, number = rr.version_number(self.old)
        target = f"{base}{number + 3}"
        rc, _, err = self.cli("bump", "--version", target, "--origin", f"{self.n + 2}=Someone Else, project X abc123",
                              "--capability", f"{self.n + 2}:{free[0]}")
        self.assertEqual(rc, 0, err)
        fork = rr.load(self.lock)[0]["fork"]
        self.assertEqual(fork["runtime_version"], target)
        self.assertEqual([p["capabilities"] for p in fork["patches"][-2:]], [[], [free[0]]])
        self.assertEqual(fork["patches"][-1]["origin"], "Someone Else, project X abc123")
        self.assertEqual(fork["capabilities"], self.doc["fork"]["capabilities"] + [free[0]])

    def refused(self, *args: str, contains: str = ""):
        rc, _, err = self.cli("bump", *args)
        self.assertEqual(rc, 1, err)
        self.assertIn(contains, err)
        self.assertEqual(self.lock.read_text(), self.text)                         # nothing written

    def test_refusals(self):
        base, number = rr.version_number(self.old)
        self.refused("--version", self.old, contains="does not follow")
        self.refused("--version", f"{base}{number - 1}", contains="does not follow")
        self.refused("--version", f"0.3.0-ps5pcgl.{number + 1}", contains="does not follow")
        self.refused("--version", f"0.2.0-ps5steam.{number + 1}", contains="does not follow")   # never the old family again
        self.refused("--version", "0.2.0", contains="is not <upstream>-ps5pcgl.<n>")
        peer = self.add_patch(self.n + 1, "a peer patch", author="Someone Else <someone@example.org>")
        self.refused(contains="give its origin")
        self.refused("--origin", "x", "--capability", "no_such_cap", contains="unknown capability")
        self.add_patch(self.n + 2, "another")
        self.refused("--origin", f"{self.n + 1}=peer", "--capability", "overlay", contains="name the patch")
        self.refused("--origin", "peer", contains="name the patch")
        peer.unlink()
        (self.patches / f"{self.n + 2:04d}-ps5steam-another.patch").unlink()
        early = self.patches / "0009-ps5steam-late.patch"
        early.write_text(patch_text("late"))
        self.refused(contains="sorts before")
        early.unlink()
        (self.patches / self.last).unlink()
        (self.patches / self.last).write_text("changed")
        self.refused(contains="changed since the lock")

    def test_inconsistent_lock_refused(self):
        def broken(change, contains):
            doc = copy.deepcopy(self.doc)
            change(doc)
            self.lock.write_text(rr.dumps(doc, self.ascii))
            text = self.lock.read_text()
            rc, _, err = self.cli("bump")
            self.assertEqual(rc, 1, err); self.assertIn(contains, err); self.assertEqual(self.lock.read_text(), text)
        broken(lambda d: d["fork"]["previous_runtime_versions"].append(d["fork"]["runtime_version"]), "both current and previous")
        broken(lambda d: d["fork"]["previous_runtime_versions"].reverse(), "ascending order")
        broken(lambda d: d["fork"].update(eboot_sha256="xyz"), "is not a digest")
        broken(lambda d: d["fork"]["previous"].update({"0.2.0-ps5steam.99": {}}), "not a previous runtime version")
        broken(lambda d: d["build"]["template"]["previous_zip_sha256"].update({d["fork"]["runtime_version"]: "0" * 64}), "names the current")
        broken(lambda d: d["fork"]["capabilities"].remove(d["fork"]["patches"][0]["capabilities"][0]), "lacks a capability")
        broken(lambda d: d["fork"]["patches"].reverse(), "file order")

    def test_second_bump_before_pin_refused(self):
        self.assertEqual(self.cli("bump")[0], 0)
        text = self.lock.read_text()
        rc, _, err = self.cli("bump")
        self.assertEqual(rc, 1); self.assertIn("not pinned yet", err)
        self.assertEqual(self.lock.read_text(), text)


class Pin(Release):
    from_pinned = True

    def bumped(self) -> str:
        self.add_patch(self.n + 1, "a title change")
        self.assertEqual(self.cli("bump")[0], 0)
        return self.new

    def test_pin_after_bump(self):
        version = self.bumped()
        zip_path = self.builds(version, eboot=b"new eboot")
        rc, out, err = self.cli("pin", "--derivation", "the same template-overlay", "--changed", "only the title",
                                "--date", "2026-11-17")
        self.assertEqual(rc, 0, err)
        self.assertIn("no package yet", out + err)
        doc, text, _ = rr.load(self.lock)
        fork, template = doc["fork"], doc["build"]["template"]
        self.assertEqual((fork["eboot_sha256"], fork["eboot_build_id"]), (sha(b"new eboot"), "ab" * 20))
        if "child_processes" in fork["capabilities"]:                               # the loader with the title (C39)
            self.assertEqual(fork["child_loader_sha256"], sha(b"\x7fELF loader"))
        self.assertEqual(template["zip_sha256"], rr.sha256_file(zip_path))
        self.assertEqual((template[f"derivation_{version}"], template[f"files_{version}"]), ("the same template-overlay", 2))
        self.assertEqual(list(template)[-2:], [f"derivation_{version}", f"files_{version}"])
        series = doc["wine_ps5"]["wine_series"]
        self.assertEqual(doc["wine_ps5"]["checks"][f"runtime_{version}"],
                         {"date": "2026-11-17", f"changed_vs_{self.old}": "only the title",
                          "wine_series": f"{series['patches']} patches, {series['sha256']}"})
        self.assertEqual(rr.problems(doc, self.patches, CAPS, pinned=True), [])   # a pinned release: the next bump may follow
        # Again with the same builds: nothing changes. The package: the lock beside it.
        package = self.out / "package" / version
        package.mkdir(parents=True)
        (package / "package.json").write_text(json.dumps({"version": version, "eboot_sha256": sha(b"new eboot")}))
        rc, out, err = self.cli("pin")
        self.assertEqual(rc, 0, err)
        self.assertEqual(self.lock.read_text(), text)
        self.assertEqual((package / f"UPSTREAM-{version}.json").read_text(), text)

    def test_pin_refusals(self):
        version = self.bumped()

        def refused(contains, *args):
            text = self.lock.read_text()
            rc, _, err = self.cli("pin", "--derivation", "d", "--changed", "c", *args)
            self.assertEqual(rc, 1, err); self.assertIn(contains, err); self.assertEqual(self.lock.read_text(), text)
        refused("runtime_build.py title first")
        self.builds(version, patches=3)
        refused("the title was built from 3 patches")
        self.builds(version, build_id="xyz")
        refused("is not a commit id")
        self.builds(version, eboot=b"x", template_version=self.old)
        refused("not " + version)
        self.builds(version, eboot=b"x")
        rc, _, err = self.cli("pin")
        self.assertEqual(rc, 1); self.assertIn("--derivation", err)
        rc, _, err = self.cli("pin", "--derivation", "d")
        self.assertEqual(rc, 1); self.assertIn("--changed", err)
        # The title of the release before: not a new build.
        old = self.doc["fork"]["eboot_sha256"]
        (self.out / "title-build/title/eboot.bin").write_bytes(b"old")
        doc = rr.load(self.lock)[0]
        doc["fork"]["previous"][self.old]["eboot_sha256"] = sha(b"old")
        self.lock.write_text(rr.dumps(doc, self.ascii))
        refused("a previous release's")
        doc["fork"]["previous"][self.old]["eboot_sha256"] = old
        self.lock.write_text(rr.dumps(doc, self.ascii))
        loader = "child_processes" in rr.load(self.lock)[0]["fork"]["capabilities"]
        if loader:                                                                  # C39: no title without its loader
            self.builds(version, eboot=b"first", loader=None)
            refused("child_processes is declared but there is no")
        # Pinned once: another build is refused, the package of another title too.
        self.builds(version, eboot=b"first")
        self.assertEqual(self.cli("pin", "--derivation", "d", "--changed", "c")[0], 0)
        self.builds(version, eboot=b"second")
        refused("a pinned release does not move")
        if loader:
            self.builds(version, eboot=b"first", loader=b"\x7fELF another loader")
            refused("fork.child_loader_sha256 is already")
        self.builds(version, eboot=b"first")
        package = self.out / "package" / version
        package.mkdir(parents=True)
        (package / "package.json").write_text(json.dumps({"version": version, "eboot_sha256": sha(b"other")}))
        rc, _, err = self.cli("pin")
        self.assertEqual(rc, 1); self.assertIn("package again", err)
        self.assertFalse((package / f"UPSTREAM-{version}.json").exists())
        # A patch added after the bump: bump first.
        (package / "package.json").unlink()
        self.add_patch(self.n + 2, "late")
        refused("runtime_build.py bump")

    def test_template_files_must_match_its_list(self):
        version = self.bumped()
        self.builds(version)
        zip_path = self.out / "template-build" / rm.template_zip_name(version)
        with zipfile.ZipFile(zip_path, "a") as z:
            z.writestr(f"{rm.zip_root(version)}runtime/template/{version}/extra.dll", b"x")
        rc, _, err = self.cli("pin", "--derivation", "d", "--changed", "c")
        self.assertEqual(rc, 1); self.assertIn("not those its template.json lists", err)

    @unittest.skipUnless((rb.OUT / "title-build/title/eboot.bin").is_file()
                         and rr.sha256_file(rb.OUT / "title-build/title/eboot.bin") == json.loads(rb.PW_LOCK.read_text())["fork"]["eboot_sha256"],
                         "no title build of the locked release here")
    def test_pin_of_the_locked_release_is_a_no_op(self):
        """The builds of the current release give exactly the pins already in the lock (the release pinned by hand)."""
        version = self.doc["fork"]["runtime_version"]
        template = rb.OUT / "template-build" / rm.template_zip_name(version)
        if not template.is_file():
            self.skipTest("no template build of the locked release here")
        doc, _ = rr.pin(self.doc, patch_dir=self.patches, capabilities=CAPS, title_dir=rb.OUT / "title-build/title",
                        template_zip=template)
        self.assertEqual(rr.dumps(doc, self.ascii), self.text)


class Unpin(Release):
    """unpin: the same, never deployed version is rebuilt from a longer series (the fold of 2026-11-17 into .23)."""
    def setUp(self):
        super().setUp()
        # unpin --version asks origin for the old name's release tag: never from a test (published_refusals mocks it).
        self.real_tags = rb.remote_release_tags
        patcher = mock.patch.object(rb, "remote_release_tags", return_value=set()); patcher.start(); self.addCleanup(patcher.stop)

    def pinned(self, eboot: bytes = b"first") -> str:
        """A pinned release on the copy: the next one (bump, pin) when the tree's lock is pinned, else the tree's
        current release pinned with fake builds (the tree's lock between unpin and pin)."""
        version = self.old
        if not rr.problems(rr.load(self.lock)[0], self.patches, CAPS, pinned=True):
            self.add_patch(self.n + 1, "a title change")
            self.assertEqual(self.cli("bump")[0], 0)
            version = self.new
        self.builds(version, eboot=eboot)
        rc, _, err = self.cli("pin", "--derivation", "d", "--changed", "c", "--date", "2026-11-17")
        self.assertEqual(rc, 0, err)
        return version

    def test_unpin_then_pin_a_new_build_of_the_same_version(self):
        version = self.pinned()
        before = rr.load(self.lock)[0]
        rc, out, err = self.cli("unpin", "--dry-run")
        self.assertEqual(rc, 0, err)
        self.assertEqual(rr.load(self.lock)[0], before)                             # dry run: nothing written
        rc, out, err = self.cli("unpin")
        self.assertEqual(rc, 0, err)
        self.assertIn(f"unpinned {version}", out + err)
        doc = rr.load(self.lock)[0]
        fork, template = doc["fork"], doc["build"]["template"]
        self.assertEqual((fork["runtime_version"], fork["eboot_sha256"], fork["eboot_build_id"], template["zip_sha256"]),
                         (version, "", "", ""))
        if "child_loader_sha256" in fork:
            self.assertEqual(fork["child_loader_sha256"], "")
        # Everything else stays: the series, previous releases, the derivation and the Wine checks.
        for key in ("patches", "previous", "previous_runtime_versions", "capabilities"):
            self.assertEqual(fork[key], before["fork"][key])
        self.assertEqual(template[f"derivation_{version}"], "d")
        self.assertEqual(doc["wine_ps5"], before["wine_ps5"])
        self.assertIn("not pinned yet", "; ".join(rr.problems(doc, self.patches, CAPS, pinned=True)))
        # A longer series of the same version: pin takes its new builds.
        path = self.add_patch(self.n + 2, "folded in")
        rc, _, err = self.cli("pin")
        self.assertEqual(rc, 1); self.assertIn("patches not in the lock", err)
        doc = rr.load(self.lock)[0]
        doc["fork"]["patches"].append({"file": path.name, "sha256": rr.sha256_file(path), "origin": "o", "capabilities": []})
        self.lock.write_text(rr.dumps(doc, self.ascii))
        self.builds(version, eboot=b"second", build_id="ef" * 20)
        rc, _, err = self.cli("pin")
        self.assertEqual(rc, 0, err)
        doc = rr.load(self.lock)[0]
        self.assertEqual((doc["fork"]["eboot_sha256"], doc["fork"]["eboot_build_id"]), (sha(b"second"), "ef" * 20))
        self.assertEqual(rr.problems(doc, self.patches, CAPS, pinned=True), [])

    def old_family(self, version: str) -> str:
        """The copy's lock with its current release under the old family's name (as 0.2.0-ps5steam.37 was before
        2026-12-14): the version, derivation_/files_ and the Wine check move to that name."""
        upstream, n = rm.version_key(version)
        old = f"{upstream}-ps5steam.{n}"
        if old == version:
            return old
        doc = rr.load(self.lock)[0]
        doc["fork"]["runtime_version"] = old
        t = doc["build"]["template"]
        # Earlier releases of the new family (a later tree's lock) go back to the old one as well: the rename is of the first.
        back = lambda v: v.replace("-ps5pcgl.", "-ps5steam.")
        f = doc["fork"]
        f["previous_runtime_versions"] = [back(v) for v in f["previous_runtime_versions"]]
        f["previous"] = {back(k): v for k, v in f.get("previous", {}).items()}
        t["previous_zip_sha256"] = {back(k): v for k, v in t.get("previous_zip_sha256", {}).items()}
        for key in ("derivation", "files"):
            if f"{key}_{version}" in t:
                t[f"{key}_{old}"] = t.pop(f"{key}_{version}")
        checks = doc.get("wine_ps5", {}).get("checks", {})
        if f"runtime_{version}" in checks:
            checks[f"runtime_{old}"] = {back(k): v for k, v in checks.pop(f"runtime_{version}").items()}
        self.lock.write_text(rr.dumps(doc, self.ascii))
        return old

    def test_unpin_renames_a_never_shipped_release_to_the_new_family(self):
        """docs/REBRAND.md: 0.2.0-ps5steam.37 (never published) became 0.2.0-ps5pcgl.37; previous releases keep their names."""
        version = self.pinned()
        old = self.old_family(version)
        upstream, n = rm.version_key(old)
        new = f"{upstream}-ps5pcgl.{n}"
        before = rr.load(self.lock)[0]
        self.assertEqual(rr.problems(before, self.patches, CAPS, pinned=True), [])
        for bad in (f"{upstream}-ps5pcgl.{n + 1}", f"{upstream}-ps5steam.{n}x", "0.3.0-ps5pcgl.%d" % n):
            rc, _, err = self.cli("unpin", "--version", bad)
            self.assertEqual(rc, 1, bad); self.assertEqual(rr.load(self.lock)[0], before)
        rc, out, err = self.cli("unpin", "--version", new)
        self.assertEqual(rc, 0, err)
        self.assertIn(f"unpinned {new} (renamed from {old})", out + err)
        doc = rr.load(self.lock)[0]
        f, t = doc["fork"], doc["build"]["template"]
        self.assertEqual((f["runtime_version"], f["eboot_sha256"], t["zip_sha256"]), (new, "", ""))
        self.assertEqual(f["previous_runtime_versions"], before["fork"]["previous_runtime_versions"])
        self.assertEqual(f["previous"], before["fork"]["previous"])
        self.assertNotIn(f"derivation_{old}", t); self.assertEqual(t[f"derivation_{new}"], before["build"]["template"][f"derivation_{old}"])
        self.assertNotIn(f"files_{old}", t)
        checks = doc["wine_ps5"]["checks"]
        self.assertNotIn(f"runtime_{old}", checks); self.assertIn(f"runtime_{new}", checks)
        self.assertEqual(list(checks)[-1], f"runtime_{new}")                       # the entry keeps its place
        self.assertNotIn(old, json.dumps(checks[f"runtime_{new}"]))
        # pin takes the builds under the new name (template zip ps5pcgl-template-<v>.zip rooted at ps5pcgl/).
        self.builds(new, eboot=b"renamed")
        rc, _, err = self.cli("pin")
        self.assertEqual(rc, 0, err)
        doc = rr.load(self.lock)[0]
        self.assertEqual(rr.problems(doc, self.patches, CAPS, pinned=True), [])
        self.assertEqual(doc["build"]["template"][f"files_{new}"], 2)
        # The new name is not renamed again, and a bump goes on from it.
        rc, _, err = self.cli("unpin", "--version", f"{upstream}-ps5steam.{n}")
        self.assertEqual(rc, 1); self.assertIn("renames", err)
        self.assertEqual(rr.next_version(new), f"{upstream}-ps5pcgl.{n + 1}")

    def test_unpin_refusals(self):
        text = self.lock.read_text()
        if rr.problems(rr.load(self.lock)[0], self.patches, CAPS, pinned=True):    # the tree's lock between unpin and pin
            rc, _, err = self.cli("unpin")
            self.assertEqual(rc, 1); self.assertIn("not a pinned release", err); self.assertEqual(self.lock.read_text(), text)
        self.pinned(eboot=b"shipped")
        text = self.lock.read_text()
        self.out.mkdir(parents=True, exist_ok=True)
        (self.out / "deploy-state.json").write_text(json.dumps(
            {"version": 1, "targets": {"10.0.0.1:2121": {"/data/homebrew/PPSA99995/eboot.bin": sha(b"shipped")}}}))
        rc, _, err = self.cli("unpin")
        self.assertEqual(rc, 1); self.assertIn("was deployed", err); self.assertEqual(self.lock.read_text(), text)
        (self.out / "deploy-state.json").write_text(json.dumps(
            {"version": 1, "targets": {"10.0.0.1:2121": {"/data/homebrew/PPSA99995/eboot.bin": sha(b"older")}}}))
        self.assertEqual(self.cli("unpin")[0], 0)
        rc, _, err = self.cli("unpin")                                              # nothing pinned any more
        self.assertEqual(rc, 1); self.assertIn("not pinned yet", err)

    def test_unpin_rename_refuses_shipped_releases(self):
        """Codex review 2026-12-14: the rename is only for an unpublished 0.2.0-ps5steam.N, N >= 37, with no shipment
        evidence - in-title deploys (pw.bin, pw-<version>/) and a published release tag refuse it like a deployed eboot."""
        version = self.pinned()
        old = self.old_family(version)
        upstream, n = rm.version_key(old)
        new = f"{upstream}-ps5pcgl.{n}"
        text = self.lock.read_text()
        self.out.mkdir(parents=True, exist_ok=True)
        state = self.out / "deploy-state.json"
        def refused(what, files):
            state.write_text(json.dumps({"version": 1, "targets": {"10.0.0.1:2121": files}}))
            rc, _, err = self.cli("unpin", "--version", new)
            self.assertEqual(rc, 1, what); self.assertIn(what, err); self.assertEqual(self.lock.read_text(), text)
        refused("deployed in-title", {f"/data/ps5pcgamelauncher-runtime/pw-{old}/pw.bin": sha(b"host")})
        refused("deployed in-title", {f"/data/ps5steam-runtime/pw-{old}/win/wine/lib/wine/x86_64-unix/ntdll.prx": "0" * 64})
        package = self.out / "package" / f"{old}-in-title"; package.mkdir(parents=True)
        (package / "package.json").write_text(json.dumps({"version": old, "eboot_sha256": sha(b"host")}))
        refused("deployed in-title", {"/data/homebrew/PPSA99587/pw.bin": sha(b"host")})
        shutil.rmtree(package)
        state.write_text(json.dumps({"version": 1, "targets": {"10.0.0.1:2121": {"/data/homebrew/PPSA99587/pw.bin": sha(b"host")}}}))
        with mock.patch.object(rb, "remote_release_tags", return_value={f"runtime-{old}"}) as tags:
            rc, _, err = self.cli("unpin", "--version", new)
        self.assertEqual(rc, 1); self.assertIn("is published", err); self.assertEqual(self.lock.read_text(), text)
        tags.assert_called_once_with(old)
        rc, out, err = self.cli("unpin", "--version", new, "--dry-run")              # no evidence: accepted
        self.assertEqual(rc, 0, err); self.assertIn(f"would unpin {new} (renamed from {old})", out + err)
        # The floor: an old-family release below .37 is never renamed, whatever the evidence says.
        doc = rr.load(self.lock)[0]
        low = f"{upstream}-ps5steam.36"
        doc["fork"]["runtime_version"] = low
        with self.assertRaisesRegex(rr.ReleaseError, "below"):
            rr.unpin(doc, patch_dir=self.patches, capabilities=CAPS, deployed=set(), version=f"{upstream}-ps5pcgl.36")

    def test_unpin_rename_needs_the_publication_check(self):
        """Codex verification 2026-12-14: when origin cannot be asked for runtime-<old> (network, git failure) the rename
        is refused, unless --offline-ok says the release was never published; remote_release_tags reports that as None."""
        version = self.pinned()
        old = self.old_family(version)
        upstream, n = rm.version_key(old)
        new = f"{upstream}-ps5pcgl.{n}"
        text = self.lock.read_text()
        with mock.patch.object(rb, "remote_release_tags", return_value=None):
            rc, _, err = self.cli("unpin", "--version", new)
            self.assertEqual(rc, 1); self.assertIn("--offline-ok", err); self.assertEqual(self.lock.read_text(), text)
            rc, out, err = self.cli("unpin", "--version", new, "--offline-ok")
            self.assertEqual(rc, 0, err); self.assertIn("--offline-ok: tag", out + err)
            self.assertIn(f"unpinned {new} (renamed from {old})", out + err)
        # The check itself: a failing git, a missing git and a timeout are "unknown"; an answer is a set.
        done = lambda code, out="": mock.Mock(returncode=code, stdout=out)
        for effect in (done(128), OSError("no git"), rb.subprocess.TimeoutExpired("git", 30)):
            with self.subTest(effect=repr(effect)), mock.patch.object(rb.subprocess, "run", side_effect=[effect]):
                self.assertIsNone(self.real_tags(old))
        with mock.patch.object(rb.subprocess, "run", return_value=done(0)):
            self.assertEqual(self.real_tags(old), set())
        with mock.patch.object(rb.subprocess, "run", return_value=done(0, f"abc\trefs/tags/runtime-{old}\n")):
            self.assertEqual(self.real_tags(old), {f"runtime-{old}"})

    def test_unpin_counts_every_consoles_record(self):
        """Codex verification 2026-12-14: deploy-state keeps one record per console; the same path on a second console
        must not hide the first console's digest (the older console still runs the release)."""
        version = self.pinned(eboot=b"shipped")
        old = self.old_family(version)
        upstream, n = rm.version_key(old)
        new = f"{upstream}-ps5pcgl.{n}"
        text = self.lock.read_text()
        self.out.mkdir(parents=True, exist_ok=True)
        state = self.out / "deploy-state.json"
        package = self.out / "package" / f"{old}-in-title"; package.mkdir(parents=True)
        (package / "package.json").write_text(json.dumps({"version": old, "eboot_sha256": sha(b"host")}))
        for name, digest, what in (("/data/homebrew/PPSA99995/eboot.bin", sha(b"shipped"), "was deployed"),
                                   ("/data/homebrew/PPSA99587/pw.bin", sha(b"host"), "deployed in-title")):
            for order in ((digest, sha(b"newer")), (sha(b"newer"), digest)):   # either insertion order of the consoles
                state.write_text(json.dumps({"version": 1, "targets": {
                    "10.0.0.1:2121": {name: order[0]}, "10.0.0.7:2121": {name: order[1]}}}))
                self.assertIn(digest, rb.deployed_eboots(state))
                for args in (("unpin",), ("unpin", "--version", new)):
                    with self.subTest(name=name, order=order, args=args):
                        rc, _, err = self.cli(*args)
                        self.assertEqual(rc, 1); self.assertIn(what, err); self.assertEqual(self.lock.read_text(), text)
        # A pw-<version>/ path in the older console's record only.
        state.write_text(json.dumps({"version": 1, "targets": {
            "10.0.0.1:2121": {f"/data/ps5pcgamelauncher-runtime/pw-{old}/pw.bin": "0" * 64},
            "10.0.0.7:2121": {"/data/homebrew/PPSA99587/pw.bin": sha(b"newer")}}}))
        rc, _, err = self.cli("unpin", "--version", new)
        self.assertEqual(rc, 1); self.assertIn("deployed in-title", err); self.assertEqual(self.lock.read_text(), text)
        # Neither console has it: accepted.
        state.write_text(json.dumps({"version": 1, "targets": {
            "10.0.0.1:2121": {"/data/homebrew/PPSA99587/pw.bin": sha(b"older")},
            "10.0.0.7:2121": {"/data/homebrew/PPSA99587/pw.bin": sha(b"newer")}}}))
        rc, out, err = self.cli("unpin", "--version", new, "--dry-run")
        self.assertEqual(rc, 0, err); self.assertIn(f"would unpin {new}", out + err)

    @unittest.skipUnless((rb.OUT / "package/0.2.0-ps5steam.36-in-title/UPSTREAM-0.2.0-ps5steam.36.json").is_file(),
                         "no lock copy of the published .36 here")
    def test_unpin_refuses_the_published_36_lock(self):
        """The real lock of the published 0.2.0-ps5steam.36 (its rollback copy): a rename is refused by the floor, and a
        plain unpin by its in-title deploy (pw-0.2.0-ps5steam.36/pw.bin in deploy-state) or its published tag."""
        lock = rb.OUT / "package/0.2.0-ps5steam.36-in-title/UPSTREAM-0.2.0-ps5steam.36.json"
        doc = rr.load(lock)[0]
        self.assertEqual(doc["fork"]["runtime_version"], "0.2.0-ps5steam.36")
        for version in ("0.2.0-ps5pcgl.36", "0.2.0-ps5steam.36x"):
            with self.subTest(version), self.assertRaises(rr.ReleaseError):
                rr.unpin(doc, patch_dir=self.patches, capabilities=CAPS, deployed=set(), version=version)
        with self.assertRaisesRegex(rr.ReleaseError, "below"):
            rr.unpin(doc, patch_dir=self.patches, capabilities=CAPS, deployed=set(), version="0.2.0-ps5pcgl.36")
        with self.assertRaisesRegex(rr.ReleaseError, "deployed in-title"):
            rr.unpin(doc, patch_dir=self.patches, capabilities=CAPS, deployed=set(),
                     deployed_paths={"/data/ps5pcgamelauncher-runtime/pw-0.2.0-ps5steam.36/pw.bin"})
        with self.assertRaisesRegex(rr.ReleaseError, "is published"):
            rr.unpin(doc, patch_dir=self.patches, capabilities=CAPS, deployed=set(), published={"runtime-0.2.0-ps5steam.36"})


if __name__ == "__main__":
    unittest.main()
