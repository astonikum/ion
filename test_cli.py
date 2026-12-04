import json
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch
import subprocess
import sys

from ion import Error
from ion_cli import task_plan


class ProjectTests(unittest.TestCase):
    def test_init(self):
        from ion_cli import create_project, main
        from ion import Compiler
        with tempfile.TemporaryDirectory() as parent, patch('tkinter.Tk'), patch(
            'tkinter.filedialog.askdirectory', return_value=parent
        ), patch('tkinter.simpledialog.askstring', return_value='sample'), patch.object(
            sys, 'argv', ['ion', 'init']
        ):
            self.assertEqual(main(), 0)
            root = Path(parent) / 'sample'
            config = json.loads((root / 'ion.json').read_text())
            Compiler((root / config['entry']).read_text()).compile()
            with self.assertRaises(Error):
                create_project(parent, 'sample')

    def test_build_options_are_local(self):
        from contextlib import redirect_stderr
        from io import StringIO
        from ion_cli import main
        for flag, value in [('--target', 'x86_64-linux-gnu'), ('--profile', 'release')]:
            for args in ([flag, value, 'build'], *([task, flag, value] for task in
                         ('run', 'execute', 'clean', 'init', 'lsp', 'custom', 'file.ion'))):
                with self.subTest(args=args), patch.object(sys, 'argv', ['ion', *args]), patch(
                    'ion_cli.project'
                ) as project, redirect_stderr(StringIO()), self.assertRaises(SystemExit) as error:
                    main()
                self.assertEqual(error.exception.code, 2)
                project.assert_not_called()

    def test_composition(self):
        tasks = {'run': ['task.build', 'task.execute'], 'all': ['task.run', 'task.clean']}
        self.assertEqual(task_plan('all', tasks), ['build', 'execute', 'clean'])
        tasks['run'] = ['task.all']
        with self.assertRaisesRegex(Error, 'cycle'):
            task_plan('all', tasks)

    def test_build_layout_and_precedence(self):
        from ion_cli import main
        import os

        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp).resolve()
            previous = os.getcwd()
            os.chdir(root)
            try:
                Path('src').mkdir()
                Path('src/main.ion').write_text('i32 main() { return 0; }')
                config = {'name': 'demo', 'target': 'x86_64-linux-gnu',
                          'profiles': {'release': {'target': 'aarch64-linux-gnu'}}}
                Path('ion.json').write_text(json.dumps(config))

                def link(command, check):
                    Path(command[-1]).write_bytes(b'binary')
                    return subprocess.CompletedProcess(command, 0)

                for flags, target, profile in [
                    ([], 'x86_64-linux-gnu', 'debug'),
                    (['--profile', 'release'], 'aarch64-linux-gnu', 'release'),
                    (['--profile', 'release', '--target', 'x86_64-windows-gnu'],
                     'x86_64-windows-gnu', 'release'),
                ]:
                    with patch.object(sys, 'argv', ['ion', 'build', *flags]), patch(
                        'ion_cli.toolchain', return_value=['clang']
                    ), patch('ion_cli.subprocess.run', side_effect=link) as driver:
                        self.assertEqual(main(), 0)
                        self.assertIn(target, driver.call_args.args[0])
                    name = 'demo.exe' if 'windows' in target else 'demo'
                    self.assertTrue(Path('build', target, profile, name).is_file())
                Path('src/main.ion').rename('src/custom.ion')
                config['entry'] = 'src/custom.ion'
                Path('ion.json').write_text(json.dumps(config))
                with patch.object(sys, 'argv', ['ion', 'build']), patch(
                    'ion_cli.toolchain', return_value=['clang']
                ), patch('ion_cli.subprocess.run', side_effect=link):
                    self.assertEqual(main(), 0)
                with patch.object(sys, 'argv', ['ion', 'clean']):
                    self.assertEqual(main(), 0)
                self.assertFalse(Path('.ion/cache').exists())
                self.assertTrue(Path('build/x86_64-linux-gnu/debug/demo').is_file())
            finally:
                os.chdir(previous)
