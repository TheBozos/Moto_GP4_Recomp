"""Player-facing migration and timing regression checks; no game data required."""
import contextlib
import json
import os
import re
import sys
import tempfile
import io
import subprocess
import tarfile
import time
import unittest
from unittest import mock
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
TOOLS = ROOT / 'tools'
sys.path.insert(0, str(TOOLS))
import apply_update
import make_release
import make_build_kit
import mgp4_build
from unittest.mock import patch
from types import SimpleNamespace

REQUIRED = (
    'MotoGP 4 Launcher.exe', 'README.txt', 'CHANGELOG.md', 'recomplauncher.json', 'LICENSES/TMB_Recomp/LICENSE',
    'LICENSES/BozoEngine/LICENSE', 'LICENSES/Moto_GP4_Recomp/LICENSE', 'source/VERSION', 'source/release.ini', 'kit/kit_manifest.json',
    'kit/python/python.exe', 'source/tools/mgp4_build.py', 'source/tools/fresh_mtimes.py',
    'source/tools/apply_update.py', 'source/release_files.txt', 'source/BozoEngine/CMakeLists.txt',
    'kit/deps/sdl3-src/CMakeLists.txt', 'kit/deps/imgui-src/imgui.cpp',
)


class ReleaseTests(unittest.TestCase):
    def test_retry_drops_failed_feature_checks_after_toolchain_relocation_changes(self):
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            cache = root / 'CMakeCache.txt'
            cache.write_text('CMAKE_HOME_DIRECTORY:INTERNAL=' + mgp4_build.ROOT +
                             '\nBOZO_ENGINE_DIR:PATH=engine\nHAVE_XINPUT_H:INTERNAL=\n', encoding='utf-8')
            (root / 'CMakeFiles').mkdir()
            (root / 'CMakeFiles/old-check').write_bytes(b'failed check')
            stamp = root / '.mgp4-toolchain-key'
            stamp.write_text('before relocation fix', encoding='utf-8')
            build = mgp4_build.Build.__new__(mgp4_build.Build)
            build.cmake_build = folder
            build.disc_dir = folder
            build.game = folder
            build.args = SimpleNamespace(build_type='Release', debug_info='no')
            build.ffmpeg_root = folder
            build.toolchain_key = lambda: 'relocated compiler'
            build.tool = lambda name: name
            build.elf = lambda: str(root / 'own-elf')
            build.fetch_args = lambda: []
            def configure(_command):
                self.assertFalse(cache.exists())
                self.assertFalse((root / 'CMakeFiles').exists())
            build.run = configure
            build.step_configure()
            self.assertEqual(stamp.read_text(encoding='utf-8').strip(), 'relocated compiler')


    def test_source_export_drains_archive_padding_before_waiting(self):
        with tempfile.TemporaryDirectory() as folder:
            base = Path(folder)
            archive = base / 'source.tar'
            content = b'native source archive\n'
            with tarfile.open(archive, 'w') as tar:
                entry = tarfile.TarInfo('source.txt')
                entry.size = len(content)
                tar.addfile(entry, io.BytesIO(content))
            producer = base / 'producer.py'
            producer.write_text('import sys\nfrom pathlib import Path\n'
                                'sys.stdout.buffer.write(Path(sys.argv[1]).read_bytes())\n'
                                'sys.stdout.buffer.write(bytes(1048576))\n', encoding='utf-8')
            command = [sys.executable, str(producer), str(archive)]
            code = ('import sys; sys.path.insert(0, %r); import make_release; '
                    'make_release.extract_tar_stream(%r, %r, %r)' %
                    (str(ROOT / 'tools'), command, str(base / 'out'), folder))
            subprocess.run([sys.executable, '-c', code], check=True, timeout=15)
            self.assertEqual((base / 'out/source.txt').read_bytes(), content)


    def test_source_cleanup_cannot_escape_the_installation(self):
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder) / 'source'
            root.mkdir()
            outside = Path(folder) / 'outside'
            outside.mkdir()
            (outside / 'keep.txt').write_bytes(b'outside source')
            (root / 'release_files.txt').write_text('../outside/keep.txt\n', encoding='utf-8')
            with patch.object(mgp4_build, 'ROOT', str(root)), self.assertRaises(mgp4_build.BuildError):
                mgp4_build.remove_stale_sources()
            self.assertEqual((outside / 'keep.txt').read_bytes(), b'outside source')


    def test_update_removes_the_retired_source_component_and_keeps_player_data(self):
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder) / 'source'
            root.mkdir()
            (root / 'release_files.txt').write_text('tools/kept.py\n', encoding='utf-8')
            for name in ('tools/kept.py', 'tools/removed.py', 'PS2Recomp/runtime.cpp', 'PS2Recomp/__pycache__/old.pyc',
                         'custom/untouched.txt', 'game/save.dat'):
                file = root / name
                file.parent.mkdir(parents=True, exist_ok=True)
                file.write_bytes(b'preserve or retire by ownership')
            with patch.object(mgp4_build, 'ROOT', str(root)):
                mgp4_build.remove_stale_sources()
            self.assertFalse((root / 'PS2Recomp').exists())
            self.assertFalse((root / 'tools/removed.py').exists())
            for name in ('tools/kept.py', 'custom/untouched.txt', 'game/save.dat'):
                self.assertEqual((root/name).read_bytes(), b'preserve or retire by ownership')


    def test_update_never_follows_a_source_directory_link(self):
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder) / 'source'
            external = Path(folder) / 'external'
            root.mkdir()
            external.mkdir()
            (root / 'tools').mkdir()
            (root / 'release_files.txt').write_text('tools/kept.py\n', encoding='utf-8')
            (external / 'keep.txt').write_bytes(b'outside source')
            if sys.platform == 'win32':
                import _winapi
                _winapi.CreateJunction(str(external), str(root / 'PS2Recomp'))
                _winapi.CreateJunction(str(external), str(root / 'tools/linked'))
            else:
                (root / 'PS2Recomp').symlink_to(external, target_is_directory=True)
                (root / 'tools/linked').symlink_to(external, target_is_directory=True)
            with patch.object(mgp4_build, 'ROOT', str(root)):
                mgp4_build.remove_stale_sources()
            self.assertEqual((external / 'keep.txt').read_bytes(), b'outside source')
            self.assertFalse((root / 'PS2Recomp').exists())
            self.assertTrue((root / 'tools/linked').exists())


    @staticmethod
    def release_source(folder, files):
        """A release's source folder: the files, dated as an unzip of the release zip dates them, and its listing."""
        root = Path(folder) / 'source'
        for name, data in files.items():
            (root / name).parent.mkdir(parents=True, exist_ok=True)
            (root / name).write_bytes(data)
        (root / 'release_files.txt').write_text(''.join(n + '\n' for n in sorted(files)) + 'release_files.txt\n',
                                                encoding='utf-8')
        return root

    @staticmethod
    def date(root, ns):
        for p in root.rglob('*'):
            if p.is_file():
                os.utime(p, ns=(ns, ns))

    def settle(self, root, out, kit=None):
        """mgp4_build's call of tools/fresh_mtimes.py (a subprocess, as on the player's PC): the times it leaves are
        the real clock's, so each test brackets them between the clock before and after."""
        with patch.object(mgp4_build, 'ROOT', str(root)), contextlib.redirect_stdout(io.StringIO()):
            before = time.time_ns()
            mgp4_build.settle_source_times(str(out), kit, script=str(TOOLS / 'fresh_mtimes.py'))
            return before, time.time_ns()

    def assertDatedBetween(self, path, span):
        # NTFS keeps 100 ns: the time kept may be up to 100 ns before the clock read before the run.
        self.assertGreaterEqual(path.stat().st_mtime_ns, span[0] - 100)
        self.assertLessEqual(path.stat().st_mtime_ns, span[1])

    def test_source_dated_in_the_future_is_dated_now(self):
        # Issue 60: the zip's commit time, read as local time west of UTC, is hours ahead; ninja then never settles.
        ahead = time.time_ns() + 3 * 3600 * 10**9
        with tempfile.TemporaryDirectory() as folder:
            root = self.release_source(folder, {'CMakeLists.txt': b'project', 'runtime/a.cpp': b'a'})
            kit = Path(folder) / 'kit'
            (kit / 'deps/sdl3-src').mkdir(parents=True)
            (kit / 'deps/sdl3-src/CMakeLists.txt').write_bytes(b'sdl')
            module = kit / 'ucrt64/share/cmake/Modules/FindPython.cmake'  # build.ninja's input too
            module.parent.mkdir(parents=True)
            module.write_bytes(b'module')
            self.date(root, ahead)
            self.date(kit, ahead)
            out = Path(folder) / 'build'
            out.mkdir()
            span = self.settle(root, out, str(kit))
            for p in (root / 'CMakeLists.txt', root / 'runtime/a.cpp', kit / 'deps/sdl3-src/CMakeLists.txt', module):
                self.assertDatedBetween(p, span)
            record = json.loads((out / mgp4_build.SOURCE_TIMES).read_text(encoding='utf-8'))
            self.assertIn('source/runtime/a.cpp', record)
            self.assertIn('deps/sdl3-src/CMakeLists.txt', record)

    def test_first_build_keeps_past_times(self):
        past = time.time_ns() - 10**12
        with tempfile.TemporaryDirectory() as folder:
            root = self.release_source(folder, {'runtime/a.cpp': b'a'})
            self.date(root, past)
            out = Path(folder) / 'build'
            out.mkdir()
            self.settle(root, out)
            self.assertEqual((root / 'runtime/a.cpp').stat().st_mtime_ns, past)

    def test_update_dates_changed_files_now_and_restores_unchanged_ones(self):
        # An update unzipped over a game built after the update's commit: its files are older than the build's.
        built = time.time_ns() - 10**12
        with tempfile.TemporaryDirectory() as folder:
            root = self.release_source(folder, {'runtime/same.cpp': b'same', 'runtime/fixed.cpp': b'old'})
            self.date(root, built)
            out = Path(folder) / 'build'
            out.mkdir()
            self.settle(root, out)
            (root / 'runtime/fixed.cpp').write_bytes(b'new')
            (root / 'runtime/added.cpp').write_bytes(b'added')
            with open(root / 'release_files.txt', 'a', encoding='utf-8') as f:
                f.write('runtime/added.cpp\n')
            self.date(root, built - 10**10)  # the update's commit, before the build
            span = self.settle(root, out)
            self.assertEqual((root / 'runtime/same.cpp').stat().st_mtime_ns, built)
            self.assertDatedBetween(root / 'runtime/fixed.cpp', span)
            self.assertDatedBetween(root / 'runtime/added.cpp', span)

    def test_update_without_a_record_over_a_build_rebuilds_everything(self):
        # No record (a build folder from before the record existed): an update cannot tell what changed.
        commit = time.time_ns() - 10**12
        with tempfile.TemporaryDirectory() as folder:
            root = self.release_source(folder, {'runtime/a.cpp': b'a'})
            self.date(root, commit)
            out = Path(folder) / 'build'
            (out / 'build').mkdir(parents=True)
            (out / 'build/build.ninja').write_bytes(b'')
            span = self.settle(root, out)
            self.assertDatedBetween(root / 'runtime/a.cpp', span)

    def test_checkout_is_left_alone(self):
        ahead = time.time_ns() + 10**12
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder) / 'source'
            root.mkdir()
            (root / 'CMakeLists.txt').write_bytes(b'project')
            os.utime(root / 'CMakeLists.txt', ns=(ahead, ahead))
            self.settle(root, Path(folder))
            self.assertEqual((root / 'CMakeLists.txt').stat().st_mtime_ns, ahead)
            self.assertFalse((Path(folder) / mgp4_build.SOURCE_TIMES).exists())

    def test_fresh_mtimes_is_the_portkit_s(self):
        # tools/fresh_mtimes.py is Recomp_Tools' portkit/fresh_mtimes.py, copied: the release carries it.
        text = (TOOLS / 'fresh_mtimes.py').read_text(encoding='utf-8')
        self.assertIn('def settle(root, state_path, listing=None', text)
        self.assertIn("'--built-marker'", text)


    def test_engine_is_a_pinned_release(self):
        # BozoEngine comes from its releases (cmake/bozo_engine.json, fetched by cmake/bozo_engine_fetch.cmake), no
        # longer from a submodule.
        self.assertFalse((ROOT / '.gitmodules').exists())
        pin = json.loads((ROOT / 'cmake/bozo_engine.json').read_text(encoding='utf-8'))
        self.assertRegex(pin['version'], r'^[0-9]+\.[0-9]+\.[0-9]+$')
        self.assertRegex(pin['sha256'], r'^[0-9a-f]{64}$')
        fetch = (ROOT / 'cmake/bozo_engine_fetch.cmake').read_text(encoding='utf-8')
        self.assertIn('EXPECTED_HASH SHA256=${bozo_engine_sha256}', fetch)
        self.assertIn('TLS_VERIFY ON', fetch)
        self.assertIn('BozoEngine/', (ROOT / '.gitignore').read_text(encoding='utf-8').splitlines())


    def test_release_rejects_game_executables(self):
        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder) / 'bad.zip'
            with zipfile.ZipFile(path, 'w') as archive:
                for name in REQUIRED:
                    archive.writestr('Moto_GP4_Recomp_Bozo/' + name, b'fixture')
                archive.writestr('Moto_GP4_Recomp_Bozo/source/hidden.dat', b'\x7fELF' + b'\0' * 100)
            self.assertTrue(any('an ELF file' in error for error in make_release.verify_zip(path)))

    def test_launcher_default_size_is_the_games(self):
        # The launcher's "Game default" names and writes the window size the game opens with when video.ini has none.
        runtime = (ROOT / 'runtime' / 'mgp4_main.cpp').read_text(encoding='utf-8')
        w = re.search(r'windowOptions\.width = (\d+);', runtime).group(1)
        h = re.search(r'windowOptions\.height = (\d+);', runtime).group(1)
        launcher = (ROOT / 'launcher' / 'src' / 'main.cpp').read_text(encoding='utf-8')
        self.assertEqual(re.findall(r'Game default \((\d+) \\xC3\\x97 (\d+)\)', launcher), [(w, h)])
        self.assertIn(f'out.width = {w};', launcher)
        self.assertIn(f'out.height = {h};', launcher)

    def test_launcher_steps_are_the_builds(self):
        # The launcher's bar counts a step mgp4_build never runs as never done: the same steps, the same weights.
        model = (ROOT / 'launcher' / 'src' / 'build_model.cpp').read_text(encoding='utf-8')
        table = re.search(r'kSteps\[\] = \{(.*?)\};', model, re.S).group(1)
        steps = [(n, float(w)) for n, w in re.findall(r'\{"(\w+)", ([\d.]+)\}', table)]
        self.assertEqual([n for n, _ in steps], mgp4_build.STEPS)
        self.assertEqual(dict(steps), {k: float(v) for k, v in mgp4_build.STEP_WEIGHTS.items()})

    def linux_release(self, folder, extra=()):
        stage = Path(folder) / 'stage'
        for name in make_release.LINUX_REQUIRED:
            file = stage / name
            file.parent.mkdir(parents=True, exist_ok=True)
            file.write_bytes(b'\x7fELF launcher' if name == 'motogp4-launcher' else b'version = 0.1.1\n')
        (stage / 'motogp4-launcher').chmod(0o755)
        for name, data in extra:
            (stage / name).parent.mkdir(parents=True, exist_ok=True)
            (stage / name).write_bytes(data)
        path = Path(folder) / 'Moto_GP4_Recomp-0.1.1-linux.tar.gz'
        make_release.tar_dir(str(stage), str(path), 'Moto_GP4_Recomp_Bozo', 1700000000)
        return path

    def test_linux_release_has_one_folder_the_launcher_and_no_other_elf(self):
        with tempfile.TemporaryDirectory() as folder:
            good = self.linux_release(folder)
            self.assertEqual(make_release.verify_tar(str(good)), [])
            with tarfile.open(good) as tf:
                if sys.platform != 'win32':
                    self.assertEqual(tf.getmember('Moto_GP4_Recomp_Bozo/motogp4-launcher').mode, 0o755)
                self.assertEqual(tf.getmember('Moto_GP4_Recomp_Bozo/README.txt').mode, 0o644)
            bad = self.linux_release(folder, [('source/tool', b'\x7fELF other'), ('game/SLUS_211.59', b'x')])
            problems = make_release.verify_tar(str(bad))
            self.assertTrue(any('source/tool: an ELF file' in p for p in problems), problems)
            self.assertTrue(any('SLUS_211.59' in p for p in problems), problems)

    def test_linux_release_is_reproducible(self):
        with tempfile.TemporaryDirectory() as a, tempfile.TemporaryDirectory() as b:
            self.assertEqual(self.linux_release(a).read_bytes(), self.linux_release(b).read_bytes())

    def test_update_installs_a_linux_release_with_its_launcher_executable(self):
        with tempfile.TemporaryDirectory() as folder:
            path = self.linux_release(folder)
            make_release.write_sha256(str(path))
            install = Path(folder) / 'install'
            (install / 'game').mkdir(parents=True)
            (install / 'game/keep.txt').write_bytes(b'player')
            out = subprocess.run([sys.executable, '-I', str(ROOT / 'tools/apply_update.py'), '--zip', str(path),
                                  '--sha256', str(path) + '.sha256', '--version', '0.1.1', '--install', str(install),
                                  '--keep-zip'], stdout=subprocess.PIPE, universal_newlines=True)
            self.assertEqual(out.returncode, 0, out.stdout)
            self.assertIn('done 0.1.1', out.stdout)
            self.assertTrue(os.access(install / 'motogp4-launcher', os.X_OK) or sys.platform == 'win32')
            self.assertEqual((install / 'game/keep.txt').read_bytes(), b'player')

    def test_an_update_stopped_half_way_keeps_the_old_version(self):
        with tempfile.TemporaryDirectory() as folder:
            path = self.linux_release(folder)
            with tarfile.open(path) as tf:  # up to 0.1.6 the archive's order is the order of the update
                names = [m.name.partition('/')[2] for m in tf.getmembers() if m.isfile()]
            self.assertEqual(names[-2:], ['source/release.ini', 'motogp4-launcher'])
            self.assertLess(max(i for i, n in enumerate(names) if n.startswith('kit/')),
                            min(i for i, n in enumerate(names) if n.startswith('source/')))
            make_release.write_sha256(str(path))
            install = Path(folder) / 'install'
            with tarfile.open(path) as tf:
                same = 'source/tools/mgp4_build.py'
                data = tf.extractfile('Moto_GP4_Recomp_Bozo/' + same).read()
            (install / same).parent.mkdir(parents=True)
            (install / same).write_bytes(data)
            os.utime(install / same, (1000000000, 1000000000))
            order = []
            argv = ['apply_update.py', '--zip', str(path), '--sha256', str(path) + '.sha256', '--version', '0.1.1',
                    '--install', str(install), '--keep-zip']
            real = apply_update.replace
            with mock.patch.object(sys, 'argv', argv), mock.patch.object(apply_update, 'say'), \
                    mock.patch.object(apply_update, 'replace', lambda s, d, o: (order.append(d), real(s, d, o))):
                apply_update.main()
            order = [os.path.relpath(p, install).replace('\\', '/') for p in order]
            self.assertEqual(order[-2:], ['source/release.ini', 'motogp4-launcher'])
            self.assertNotIn(same, order)  # unchanged: left alone, its time too
            self.assertEqual(os.path.getmtime(install / same), 1000000000)

    def test_update_refuses_a_link_in_a_linux_release(self):
        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder) / 'linked.tar.gz'
            with tarfile.open(path, 'w:gz') as tf:
                link = tarfile.TarInfo('Moto_GP4_Recomp_Bozo/source/escape')
                link.type, link.linkname = tarfile.SYMTYPE, '/etc'
                tf.addfile(link)
            with self.assertRaises(apply_update.UpdateError):
                apply_update.Archive(str(path))


class LinuxBuildTests(unittest.TestCase):
    def test_missing_tools_are_named_with_the_distribution_command(self):
        with patch.object(mgp4_build.shutil, 'which', lambda name, **_k: None if name == 'ninja' else '/usr/bin/' + name), \
                patch.object(mgp4_build.subprocess, 'run', lambda cmd, **_k: SimpleNamespace(
                    returncode=1 if cmd[-1] in ('libavutil', 'x11', 'wayland-client') else 0)):
            missing = mgp4_build.linux_missing()
        self.assertEqual(missing, ['ninja', 'FFmpeg (libavutil)', 'X11 or Wayland (x11 or wayland-client)'])
        with patch.object(mgp4_build, 'linux_family', lambda: 'fedora'):
            self.assertIn('sudo dnf install', mgp4_build.linux_missing_message(missing))
        with patch.object(mgp4_build, 'steamos', lambda: True):
            self.assertIn('AppImage', mgp4_build.linux_missing_message(missing))
        with patch.object(mgp4_build, 'linux_family', lambda: None):
            self.assertIn('sudo apt install', mgp4_build.linux_missing_message(missing))

    def test_a_linux_kit_gives_the_libraries_sources_and_keeps_the_system_toolchain(self):
        with tempfile.TemporaryDirectory() as folder:
            kit = Path(folder) / 'kit'
            (kit / 'deps').mkdir(parents=True)
            (kit / 'kit_manifest.json').write_text('{"platform": "linux"}')
            args = SimpleNamespace(out=str(Path(folder) / 'out'), game=None, toolchain=None, fetch_cache=None,
                                   debug_info=None, kit=str(kit), no_kit=False)
            build = mgp4_build.Build(args)
            self.assertEqual(build.kit, str(kit))
            self.assertIsNone(args.toolchain)
            self.assertIsNone(build.ffmpeg_root)
            self.assertEqual(args.fetch_cache, str(kit / 'deps'))

    @unittest.skipIf(sys.platform == 'win32', 'the AppImage is for Linux')
    def test_a_linux_kit_with_a_compiler_uses_it_and_nothing_of_the_players(self):
        with tempfile.TemporaryDirectory() as folder:
            kit = Path(folder) / 'kit'
            (kit / 'deps').mkdir(parents=True)
            (kit / 'ffmpeg').mkdir()
            (kit / 'toolchain' / 'bin').mkdir(parents=True)
            (kit / 'toolchain' / mgp4_build.LINUX_KIT_CMAKE).write_text('')
            (kit / 'kit_manifest.json').write_text('{"platform": "linux"}')
            args = SimpleNamespace(out=str(Path(folder) / 'out'), game=None, toolchain=None, fetch_cache=None,
                                   debug_info=None, kit=str(kit), no_kit=False)
            with patch.dict(mgp4_build.os.environ, {'CXXFLAGS': '-O0', 'CPATH': '/x', 'PKG_CONFIG_PATH': '/y'}):
                build = mgp4_build.Build(args)
            self.assertEqual(build.linux_kit, str(kit / 'toolchain'))
            self.assertEqual(args.toolchain, build.linux_kit)
            self.assertEqual(build.ffmpeg_root, str(kit / 'ffmpeg'))
            for name in ('CXXFLAGS', 'CPATH', 'PKG_CONFIG_PATH'):
                self.assertNotIn(name, build.env)

    def test_the_newest_glibc_a_launcher_asks_for(self):
        self.assertEqual(make_release.newest_glibc(b'\x7fELF\0GLIBC_2.9\0GLIBC_2.35\0GLIBC_2.4\0GLIBCXX_3.4.30\0'), (2, 35))
        self.assertEqual(make_release.newest_glibc(b'\x7fELF'), (0, 0))

    def test_the_appimage_goes_with_its_sources(self):
        with tempfile.TemporaryDirectory() as folder:
            release = make_release.Release.__new__(make_release.Release)
            release.out, release.version = folder, '9.9.9'
            self.assertIsNone(release.appimage())
            path = Path(folder) / make_release.appimage_name('9.9.9')
            path.write_bytes(b'x')
            make_release.write_sha256(str(path))
            self.assertEqual(release.appimage(), str(path))
            self.assertIn('--play', '\n'.join(make_release.appimage_download_lines(path.name, '0' * 64)))


class DiscBuildTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        mgp4_build.load_engine()

    def test_a_modified_executable_is_rejected(self):
        import hashlib
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            for name in mgp4_build.DISC_HASHES:
                (root / name).write_bytes(name.encode())
            hashes = {n: hashlib.sha1((root/n).read_bytes()).hexdigest() for n in mgp4_build.DISC_HASHES}
            b = mgp4_build.Build.__new__(mgp4_build.Build)
            b.args = SimpleNamespace(disc=folder)
            with patch.object(mgp4_build, 'DISC_HASHES', hashes):
                b.step_verify()
                (root/mgp4_build.ELF_NAME).write_bytes(b'modified')
                with self.assertRaisesRegex(mgp4_build.BuildError, mgp4_build.ELF_NAME): b.step_verify()

    def test_only_required_disc_inputs_are_extracted(self):
        for name in mgp4_build.DISC_FILES: self.assertTrue(mgp4_build.Build.wanted(name.lower()))
        for name in ('SLUS_211.59', 'system.cnf', 'MODULES/NUFILE.IRX', 'modules/nusound.irx', 'MODULES/NUSNDSTR.IRX'):
            self.assertTrue(mgp4_build.Build.wanted(name), name)
        # The game reads the rest from disc.iso: its archives, movies, streams, the other IOP modules, the network
        # programs (online is out of scope).
        for name in ('save.dat', 'MOTOGP.DAT', 'GP4MOVIE.BIN', 'BGM_NPS.BIN', 'CHEERNPS.BIN', 'NET.ELF', 'NETGUI2.ELF',
                     '../SLUS_211.59', 'MODULES/LIBSD.IRX', 'MODULES/LGAUD.IRX', 'MODULES/X/NUFILE.IRX',
                     'IOPRP310.IMG', 'DNAS310.IMG'):
            self.assertFalse(mgp4_build.Build.wanted(name), name)

    def test_same_sized_old_image_is_replaced(self):
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            selected = root / 'selected.iso'; selected.write_bytes(b'new image')
            game = root / 'game'; game.mkdir()
            (game/'disc.iso').write_bytes(b'old image')
            disc = SimpleNamespace(image=SimpleNamespace(size=2048, sector_size=2048), close=lambda: None)
            b = mgp4_build.Build.__new__(mgp4_build.Build); b.game = str(game)
            with patch.object(mgp4_build.ps2_disc, 'Disc', return_value=disc): b.place_image(str(selected))
            self.assertEqual((game/'disc.iso').read_bytes(), b'new image')

    def test_archive_requires_tmb_attribution_and_version(self):
        with tempfile.TemporaryDirectory() as folder:
            p = Path(folder)/'release.zip'
            with zipfile.ZipFile(p,'w') as z:
                for name in REQUIRED: z.writestr('Moto_GP4_Recomp_Bozo/'+name,b'fixture')
            self.assertEqual(make_release.verify_zip(p), [])
            with zipfile.ZipFile(p,'a') as z: z.writestr('Moto_GP4_Recomp_Bozo/source/E01C01.SCP',b'game')
            self.assertTrue(any('E01C01.SCP' in e for e in make_release.verify_zip(p)))

class ResumeTests(unittest.TestCase):
    def test_deleted_game_assets_force_staging_again(self):
        with tempfile.TemporaryDirectory() as folder:
            b = mgp4_build.Build.__new__(mgp4_build.Build)
            b.args = SimpleNamespace()
            b.game = b.cmake_build = b.disc_dir = folder
            self.assertFalse(b.outputs_present('stage'))
            for name in ('motogp4'+mgp4_build.EXE, 'mgp4.elf', 'mgp4_symbols.txt', 'disc.iso', 'mgp4_build.json'):
                p = Path(folder)/name; p.parent.mkdir(parents=True,exist_ok=True); p.write_bytes(b'fixture')
            self.assertTrue(b.outputs_present('stage'))
            (Path(folder)/'mgp4.elf').unlink()
            self.assertFalse(b.outputs_present('stage'))

class CleanEnvironmentTests(unittest.TestCase):
    def test_windows_system_variables_survive_uppercase_keys(self):
        import os
        values = {'SYSTEMROOT':r'C:\Windows','WINDIR':r'C:\Windows','COMSPEC':r'C:\Windows\System32\cmd.exe',
                  'PATH':r'C:\msys64\ucrt64\bin','MSYSTEM':'UCRT64'}
        for clean in (make_release.clean_env, make_build_kit.clean_env):
            with patch.dict(os.environ,values,clear=True): env = clean()
            for name in ('SYSTEMROOT','WINDIR','COMSPEC'): self.assertEqual(env[name],values[name])
            self.assertNotIn('MSYSTEM',env)
            self.assertNotIn('msys64',env['PATH'])


class RecompLauncherTests(unittest.TestCase):
    """recomplauncher.json (RecompLauncher's manifest, recomplauncher.com/sdk) and what it runs."""

    def test_built_stamps(self):
        # A build writes built_from.ini (MotoGP 4 Launcher) and built_<VERSION>.ini (RecompLauncher's done), and
        # removes an older version's file: after an update, RecompLauncher finds its done file missing and rebuilds.
        with tempfile.TemporaryDirectory() as game:
            Path(game, 'built_0.1.4.ini').write_text('version = 0.1.4\n', encoding='utf-8')
            Path(game, 'built_from.ini').write_text('version = 0.1.4\n', encoding='utf-8')
            mgp4_build.Build.write_built_from(SimpleNamespace(game=game))
            names = sorted(os.listdir(game))
            self.assertEqual(names, sorted(['built_from.ini', mgp4_build.built_stamp_name()]))
            self.assertEqual(Path(game, 'built_from.ini').read_text(encoding='utf-8').splitlines()[1:],
                             Path(game, mgp4_build.built_stamp_name()).read_text(encoding='utf-8').splitlines()[1:])

    def manifest(self):
        return json.loads((ROOT / 'recomplauncher.json').read_text(encoding='utf-8'))

    def test_progress_lines_follow_the_steps(self):
        self.assertEqual(mgp4_build.progress_line(('PROGRESS', 'verify', '1/7', 'Checking the disc')),
                         'progress 0.000 Checking the disc')
        before = sum(mgp4_build.STEP_WEIGHTS[s] for s in mgp4_build.STEPS[:mgp4_build.STEPS.index('compile')])
        half = (before + mgp4_build.STEP_WEIGHTS['compile'] / 2) / sum(mgp4_build.STEP_WEIGHTS.values())
        self.assertEqual(mgp4_build.progress_line(('PERCENT', 'compile', 50)),
                         'progress %.3f Compiling (this takes a while) (50%%)' % half)
        for other in (('SKIP', 'verify', '1/7'), ('DONE', 'stage', '7/7', 1.0), ('INFO', 'total', '1 s'),
                      ('ERROR', 'compile', 'x')):
            self.assertIsNone(mgp4_build.progress_line(other))
        self.assertEqual(set(mgp4_build.STEP_WEIGHTS), set(mgp4_build.STEPS))
        shares = []
        for step in mgp4_build.STEPS:
            for parts in (('PROGRESS', step, '', ''), ('PERCENT', step, 37), ('PERCENT', step, 100)):
                shares.append(float(mgp4_build.progress_line(parts).split()[1]))
        self.assertEqual(shares, sorted(shares))
        self.assertTrue(0 <= shares[0] and shares[-1] < 1)

    def test_a_missing_disc_says_why_and_an_earlier_build_keeps_one(self):
        with tempfile.TemporaryDirectory() as folder:
            def run(*extra):
                return subprocess.run([sys.executable, '-I', '-X', 'utf8', str(ROOT / 'tools' / 'mgp4_build.py'),
                                       '--out', str(Path(folder) / 'build'), '--game', str(Path(folder) / 'game')]
                                      + list(extra), capture_output=True, text=True, encoding='utf-8')
            r = run('--progress-lines')
            self.assertEqual(r.returncode, 1)
            self.assertIn('ERROR verify no disc image given', r.stdout.strip().splitlines()[-1])
            # No --disc: the disc image an earlier build kept in the game folder (keeps_copy). Here it is not a disc.
            (Path(folder) / 'game').mkdir()
            (Path(folder) / 'game' / 'disc.iso').write_bytes(b'\0' * 65536)
            r = run('--check')
            self.assertEqual(r.returncode, 1)
            self.assertIn('ERROR verify disc.iso', r.stdout)

    def test_manifest_runs_what_the_release_ships(self):
        m = self.manifest()
        self.assertEqual(m['format'], 1)
        disc = m['inputs'][0]
        self.assertEqual(disc['id'], 'game')
        self.assertEqual(disc['check']['iso9660'], mgp4_build.ELF_NAME)
        self.assertEqual(disc['check']['ids'], ['SLUS-21159'])
        # The image this port is made with (USA, SLUS-21159): its size and CRC-32 (not checked against Redump).
        self.assertEqual(disc['dumps'], [{'name': 'USA', 'size': 1239285760, 'crc32': '6064a63d'}])
        prepare, start = m['prepare'], m['start']
        # Windows: the kit's Python; Linux: kit/python3, the system's (the first that exists runs).
        self.assertEqual(prepare['program'], ['kit/python/python.exe', 'kit/python3'])
        self.assertIn('kit/python/python.exe', REQUIRED)
        self.assertIn('kit/python3', make_release.LINUX_REQUIRED)
        self.assertTrue(make_release.LINUX_PYTHON3.startswith('#!/bin/sh'))
        self.assertIn('{install}/source/tools/mgp4_build.py', prepare['args'])
        self.assertIn('source/tools/mgp4_build.py', REQUIRED)
        # The disc as one argument: RecompLauncher leaves it out when the player's copy is gone (keeps_copy).
        self.assertTrue(prepare['keeps_copy'])
        self.assertEqual([a for a in prepare['args'] if '{input:game}' in a], ['--disc={input:game}'])
        help_text = subprocess.run([sys.executable, '-I', str(ROOT / 'tools' / 'mgp4_build.py'), '--help'],
                                   capture_output=True, text=True, check=True).stdout
        for flag in (a.split('=', 1)[0] for a in prepare['args'] if a.startswith('--')):
            self.assertIn(flag, help_text)
        self.assertIn('--progress-lines', prepare['args'])
        # Named after the version, so RecompLauncher builds the game again after an update (bump it with VERSION).
        version = (ROOT / 'VERSION').read_text(encoding='utf-8').strip()
        self.assertEqual(prepare['done'], ['{install}/game/built_%s.ini' % version])
        self.assertEqual(mgp4_build.built_stamp_name(), 'built_%s.ini' % version)
        self.assertEqual(start['program'], ['game/' + mgp4_build.GAME_EXE + '.exe', 'game/' + mgp4_build.GAME_EXE])
        self.assertEqual(set(m['system']), {'windows', 'linux'})
        # The game folder holds the prepared ELF (mgp4.elf), the symbol map and disc.iso, not the disc's SLUS_211.59.
        self.assertEqual(start['args'], ['--elf', '{install}/game/mgp4.elf', '--iso', '{install}/game/disc.iso',
                                         '--symbols', '{install}/game/mgp4_symbols.txt'])
        built = (ROOT / 'tools' / 'mgp4_build.py').read_text(encoding='utf-8')
        self.assertIn("'mgp4.elf'", built)
        self.assertIn("'mgp4_symbols.txt'", built)
        # Everything the game writes (cards, settings, logs, save states) in RecompLauncher's {data}.
        self.assertEqual(start['env'], {'PS2X_USER_DIR': '{data}'})
        self.assertEqual(m['saves'], ['{data}/mc0', '{data}/mc1'])

    def test_settings_are_keys_the_game_reads(self):
        m = self.manifest()
        configs = {c.get('id', 'main'): c for c in m['config']}
        self.assertEqual(configs['main'], {'format': 'ini', 'file': [{'path': '{data}/video.ini'}]})
        self.assertEqual(set(configs), {'main', 'motogp4'})  # motogp4: the port's own (runtime/mgp4_options.cpp)
        self.assertEqual(configs['motogp4']['file'], [{'path': '{data}/motogp4.ini'}])
        engine = ROOT / 'BozoEngine' / 'runtime' / 'app' / 'video_settings.cpp'
        if not engine.is_file():
            self.skipTest('BozoEngine not fetched (cmake -P cmake/bozo_engine_fetch.cmake)')
        # video.ini: BozoEngine's writer, keys in [video].
        written = {'main': set(re.findall(r'<< "([a-z_]+) = "', engine.read_text(encoding='utf-8')))}
        # motogp4.ini: the port's writer, keys without a section.
        options = (ROOT / 'runtime' / 'mgp4_options.cpp').read_text(encoding='utf-8')
        written['motogp4'] = set(re.findall(r'<< "([a-z_]+) = "', options))
        ids = [s['id'] for s in m['settings']]
        self.assertEqual(len(ids), len(set(ids)))
        for setting in m['settings']:
            where = setting.get('in', 'main')
            keys = set(setting['defaults'])
            for choice in setting['choices']:
                self.assertEqual(set(choice['set']), keys, setting['id'])
            for key in keys:
                if where == 'main':
                    section, name = key.split('/')
                    self.assertEqual(section, 'video')
                else:
                    self.assertNotIn('/', key)
                    name = key
                self.assertIn(name, written[where], setting['id'])
            values = [c['set'][k] for c in setting['choices'] for k in keys]
            self.assertEqual(len(values), len(set(values)), setting['id'])
            self.assertIn(setting['defaults'], [c['set'] for c in setting['choices']], setting['id'])

    def test_release_zip_carries_the_manifest_at_its_top(self):
        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder) / 'no_manifest.zip'
            with zipfile.ZipFile(path, 'w') as archive:
                for name in REQUIRED:
                    if name != 'recomplauncher.json':
                        archive.writestr('Moto_GP4_Recomp_Bozo/' + name, b'fixture')
            self.assertIn('Moto_GP4_Recomp_Bozo/recomplauncher.json is missing', make_release.verify_zip(path))

if __name__ == '__main__': unittest.main()
