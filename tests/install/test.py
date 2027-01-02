#!/usr/bin/env python3
"""Tests get.sh, install.sh, uninstall.sh and package.sh with small stand-ins for the emulator. Nothing is downloaded.

On a Mac it uses the real codesign, cp and unzip. Elsewhere the Mac commands are stubs.
The stand-in for Google's download has terms of its own to accept, so that the question can be tested."""
import hashlib, os, platform, pty, shutil, subprocess, sys, tempfile, unittest, zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
MAC = platform.system() == "Darwin"
PROGRAMS = ["emulator", "qemu/darwin-aarch64/qemu-system-aarch64"]
STUBS = {
    "uname": 'case $1 in -m) echo arm64 ;; *) echo Darwin ;; esac',
    "ioreg": "true", "codesign": "true", "xattr": "true",
    "cp": 'if [ "$1" = -Rc ]; then shift; exec /bin/cp -R "$@"; fi; exec /bin/cp "$@"',
}


def write(path, text, mode=0o644):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(text)
    path.chmod(mode)


def emulator(folder, version, build, who):
    for p in PROGRAMS:
        write(folder / p, f'#!/bin/sh\nif [ "$1" = -list-avds ]; then echo "INFO | log"; cat "$HOME/avds"; else echo {who} {version} $ERHAI_ACCEL "$@"; fi\n', 0o755)
    write(folder / "lib64/libx.dylib", who)
    write(folder / "lib64/libQt.dylib", "qt")
    write(folder / "NOTICE.txt", "n")
    write(folder / "NOTICE.csv", "n")
    write(folder / "source.properties", f"Pkg.Revision={version}\nPkg.BuildId={build}\n")


def digest(path, kind):
    return hashlib.new(kind, path.read_bytes()).hexdigest()


class Install(unittest.TestCase):
    def setUp(self):
        self.tmp = Path(tempfile.mkdtemp(prefix="erhai test ")).resolve()    # with a space, on purpose
        self.addCleanup(shutil.rmtree, self.tmp)
        self.home, self.sdk, self.base = self.tmp / "home", self.tmp / "sdk", self.tmp / "base"
        self.app = self.home / "Library/Android/erhai-emulator"
        self.home.mkdir(); self.sdk.mkdir(); self.base.mkdir()
        self.env = {"HOME": str(self.home), "ANDROID_HOME": str(self.sdk), "PATH": os.environ["PATH"], "TMPDIR": str(self.tmp),
                    "ERHAI_BASE": self.base.as_uri(), "ERHAI_NO_DRIVER": "1", "LC_ALL": "C", "SHELL": "/bin/zsh"}
        if not MAC:
            for name, body in STUBS.items():
                write(self.tmp / "bin" / name, f"#!/bin/sh\n{body}\n", 0o755)
            self.env["PATH"] = f"{self.tmp / 'bin'}:{self.env['PATH']}"
        for name in ("install.sh", "uninstall.sh", "erhai-emulator"):
            shutil.copy(ROOT / "release" / name, self.base)
        write(self.home / "avds", "One\n")
        self.rows = [self.release("2.0", "200"), self.release("1.0", "100")]
        self.table()

    def release(self, version, build):
        """Packs a stand-in for one official version with package.sh, and its official zip."""
        official, files = self.tmp / f"official {version}", self.tmp / f"files {version}"
        emulator(official, version, build, "official")
        emulator(files, version, build, "gunyah")
        for name in ("source.properties", "NOTICE.txt", "NOTICE.csv", "lib64/libQt.dylib"):
            (files / name).unlink()
        subprocess.run(["bash", ROOT / "release/package.sh", "0.1", files, official, self.base], check=True, stdout=subprocess.DEVNULL,
                       env={"PATH": os.environ["PATH"]})
        package = f"erhai-emulator-0.1-for-{version}"
        archive, zipped = self.base / f"{package}.tar.xz", self.base / f"emulator-{build}.zip"
        with zipfile.ZipFile(zipped, "w") as z:
            for f in sorted(official.rglob("*")):
                if f.is_file():
                    z.write(f, "emulator/" + str(f.relative_to(official)))
        return [version, build, package, archive.as_uri(), digest(archive, "sha256"), zipped.as_uri(), digest(zipped, "sha1")]

    def table(self):
        write(self.base / "versions.tsv", "# comment\n" + "".join("\t".join(r) + "\n" for r in self.rows))

    def get(self, *args, answer=None, ok=True, **env):
        """Runs get.sh the way the README says, from a pipe. answer: typed in a terminal; None: there is no terminal."""
        return self.run_it(["bash", "-c", 'cat "$0" | bash -s -- "$@"', str(ROOT / "get.sh"), *args], {**self.env, **env}, answer, ok)

    def run_it(self, command, env, answer, ok):
        if answer is None:
            r = subprocess.run(command, env=env, start_new_session=True, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
            out, code = r.stdout.decode(), r.returncode
        else:
            pid, fd = pty.fork()
            if pid == 0:
                os.execvpe("bash", command, env)
            os.write(fd, (answer + "\n").encode())
            out = b""
            while True:
                try:
                    data = os.read(fd, 4096)
                except OSError:
                    break
                if not data:
                    break
                out += data
            code, out = os.waitstatus_to_exitcode(os.waitpid(pid, 0)[1]), out.decode()
            os.close(fd)
        self.assertEqual(code == 0, ok, out)
        return out

    def launch(self, *args, answer=None, ok=True):
        """Starts the command the way a new terminal finds it: by its name, in some other folder."""
        return self.run_it(["bash", "-c", '. "$HOME/.zshrc"; cd /; exec erhai-emulator "$@"', "-", *args], self.env, answer, ok)

    def start(self):
        out = self.launch().splitlines()[-1]
        self.assertTrue(out.endswith(" -avd One"), out)
        return out[:-len(" -avd One")]

    def left(self):
        return sorted(p.name for p in self.app.iterdir()) if self.app.exists() else []

    def test_takes_the_package_for_the_sdk(self):
        emulator(self.sdk / "emulator", "1.0", "100", "official")
        before = self.files()
        self.get()
        self.assertEqual(self.start(), "gunyah 1.0 gunyah")
        self.assertEqual(self.left(), ["1.0-100", "bin", "erhai-emulator", "last-avd", "studio-sdks", "uninstall.sh"])
        self.assertEqual((self.app / "1.0-100/lib64/libQt.dylib").read_text(), "qt")
        self.get()    # again, as an update
        self.assertFalse((self.app / "1.0-100/emulator.official").exists())
        after, launcher = self.files(), self.sdk / "emulator/emulator"
        self.assertEqual(after.pop(self.sdk / "emulator/emulator.official"), before.pop(launcher))    # also after the second time
        after.pop(launcher)
        self.assertEqual(before, after)    # nothing else in the SDK

    def files(self):
        return {p: p.read_bytes() for p in self.sdk.rglob("*") if p.is_file()}

    def studio(self, *args):
        """Starts the emulator the way Android Studio does."""
        return subprocess.run([self.sdk / "emulator/emulator", *args], env=self.env, cwd="/", check=True, capture_output=True, text=True).stdout.strip()

    def test_android_studio_starts_it(self):
        emulator(self.sdk / "emulator", "1.0", "100", "official")
        before = self.files()
        self.get(ERHAI_NO_STUDIO="1")
        self.assertEqual(before, self.files())
        self.get()
        self.assertEqual(self.studio("-avd", "My One", "-qt-hide-window"), "gunyah 1.0 gunyah -avd My One -qt-hide-window")
        emulator(self.sdk / "emulator", "3.0", "300", "official")    # the SDK Manager updated it, and leaves files that it doesn't know
        before = {**self.files()}
        before.pop(self.sdk / "emulator/emulator.official")
        self.assertEqual(self.studio("-version"), "official 3.0 -version")
        self.get(answer="yes")
        self.assertEqual(self.studio("-version"), "gunyah 2.0 gunyah -version")
        subprocess.run([self.app / "uninstall.sh"], env=self.env, check=True, stdout=subprocess.DEVNULL)
        self.assertEqual(before, self.files())    # the new official one, not the old
        self.assertEqual(self.left(), [])

    def test_uninstall_leaves_an_updated_sdk(self):
        emulator(self.sdk / "emulator", "1.0", "100", "official")
        self.get()
        shutil.rmtree(self.sdk / "emulator")
        emulator(self.sdk / "emulator", "3.0", "300", "official")
        before = self.files()
        subprocess.run([self.app / "uninstall.sh"], env=self.env, check=True, stdout=subprocess.DEVNULL)
        self.assertEqual(before, self.files())

    def test_downloads_when_the_sdk_has_another(self):
        emulator(self.sdk / "emulator", "3.0", "300", "official")
        self.assertIn("accept", self.get(answer="yes"))
        self.assertEqual(self.start(), "gunyah 2.0 gunyah")
        self.assertEqual(self.left(), ["2.0-200", "bin", "erhai-emulator", "last-avd", "official-2.0-200", "studio-sdks", "uninstall.sh"])
        (self.base / "emulator-200.zip").unlink()    # an update uses the one that was kept, and has no new terms to ask about
        self.assertNotIn("accept", self.get())
        self.get("--emulator", "1.0", answer="yes")    # a second version next to it
        self.assertEqual(self.start(), "gunyah 1.0 gunyah")
        self.assertTrue((self.app / "2.0-200/emulator").exists())

    def test_terms_are_never_accepted_for_the_user(self):
        for answer in ("no", "", "y"):
            self.assertIn("not accepted", self.get(answer=answer, ok=False))
        self.assertIn("run this in a terminal", self.get(ok=False))
        self.assertEqual(self.left(), [])

    def test_goes_on_with_a_download(self):
        zipped = self.base / "emulator-200.zip"
        write(self.app / ".download/.erhai-emulator", "")
        (self.app / ".download/emulator-200.zip").write_bytes(zipped.read_bytes()[:500])
        self.get(answer="yes")
        self.assertEqual(self.start(), "gunyah 2.0 gunyah")

    def test_refuses_a_wrong_checksum(self):
        emulator(self.sdk / "emulator", "1.0", "100", "official")
        good = self.rows[1][4]
        self.rows[1][4] = "0" * 64
        self.table()
        self.assertIn("wrong checksum", self.get(ok=False))
        self.assertEqual(self.left(), [".download"])
        self.rows[1][4] = good
        self.table()
        self.get()
        self.assertEqual(self.start(), "gunyah 1.0 gunyah")

    def test_list_and_unknown_version(self):
        out = self.get("--list")
        self.assertIn("2.0 (200)", out)
        self.assertIn("1.0 (100)", out)
        self.assertIn("no package for emulator 9.9", self.get("--emulator", "9.9", ok=False))

    def test_own_official_folder(self):
        self.get(ERHAI_OFFICIAL=str(self.tmp / "official 1.0"))
        self.assertEqual(self.start(), "gunyah 1.0 gunyah")
        self.assertIn("is not 2.0", self.get("--emulator", "2.0", ok=False, ERHAI_OFFICIAL=str(self.tmp / "official 1.0")))

    def test_leaves_folders_that_it_did_not_make(self):
        emulator(self.sdk / "emulator", "1.0", "100", "official")
        write(self.app / "1.0-100/mine", "")
        self.assertIn("not from this script", self.get(ok=False))
        self.assertTrue((self.app / "1.0-100/mine").exists())

    def test_chooses_the_avd(self):
        emulator(self.sdk / "emulator", "1.0", "100", "official")
        self.get()
        write(self.home / "avds", "")
        self.assertIn("no AVD yet", self.launch(ok=False))
        write(self.home / "avds", "One\nTwo\nThree\n")
        self.assertIn("several AVDs", self.launch(ok=False))    # nobody to ask, and nothing remembered
        self.assertIn("-avd Two -memory 1536", self.launch("-memory", "1536", answer="2"))
        self.assertIn("-avd Two", self.launch(answer=""))
        self.assertIn("-avd Two", self.launch())
        self.assertIn("-avd Three", self.launch(answer="9\nThree"))
        self.assertTrue(self.launch("-avd", "One", "-no-window").endswith("gunyah -avd One -no-window\n"))
        self.assertIn("-avd One", self.launch(answer=""))
        self.assertIn("gunyah @Two", self.launch("@Two"))
        self.assertIn("gunyah -version", self.launch("-version"))
        self.get()    # an update remembers it too
        self.assertIn("-avd Two", self.launch())

    def test_shell_startup_file(self):
        emulator(self.sdk / "emulator", "1.0", "100", "official")
        rc, real = self.home / ".zshrc", self.home / "dotfiles/zshrc"
        write(real, "alias a=b")    # no newline at its end
        rc.symlink_to(real)
        self.get()
        self.get()
        self.assertEqual(len(real.read_text().splitlines()), 2)
        self.assertEqual(self.start(), "gunyah 1.0 gunyah")
        subprocess.run([self.app / "uninstall.sh"], env=self.env, check=True, stdout=subprocess.DEVNULL)
        self.assertTrue(rc.is_symlink())
        self.assertEqual(real.read_text(), "alias a=b\n")
        self.get(ERHAI_NO_PATH="1")
        self.assertEqual(real.read_text(), "alias a=b\n")

    def test_uninstall(self):
        emulator(self.sdk / "emulator", "1.0", "100", "official")
        custom = self.tmp / "custom"
        self.get(ERHAI_HOME=str(custom))
        self.assertIn(custom.name, (self.home / ".zshrc").read_text())
        self.get("--emulator", "2.0", answer="yes", ERHAI_HOME=str(custom))
        self.get()
        write(custom / "mine/file", "")
        subprocess.run([custom / "uninstall.sh"], env=self.env, check=True, stdout=subprocess.DEVNULL)
        self.assertEqual([p.name for p in custom.iterdir()], ["mine"])
        self.assertNotIn(custom.name, (self.home / ".zshrc").read_text())
        self.assertEqual(self.start(), "gunyah 1.0 gunyah")    # the other place is still there
        subprocess.run([self.app / "uninstall.sh"], env=self.env, check=True, stdout=subprocess.DEVNULL)
        self.assertFalse(self.app.exists())
        self.assertTrue((self.sdk / "emulator/emulator").exists())


if __name__ == "__main__":
    sys.exit(unittest.main())
