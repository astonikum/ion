import argparse
import importlib.util
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile

from ion import Error
from ion_packages import build_packages


def component(value, field):
    if (not isinstance(value, str) or not re.fullmatch(r'[A-Za-z0-9_][A-Za-z0-9_.-]*', value)
            or value.endswith('.') or re.fullmatch(r'(?i:CON|PRN|AUX|NUL|COM[1-9]|LPT[1-9])', value.split('.')[0])):
        raise Error(f'invalid {field}: {value!r}')
    return value


def mapping(value, field):
    if not isinstance(value, dict):
        raise Error(f'{field} must be an object')
    return value


def toolchain():
    for tool in ('zig', 'clang'):
        if path := shutil.which(tool):
            return [path, 'cc'] if tool == 'zig' else [path]
    if importlib.util.find_spec('ziglang'):
        return [sys.executable, '-m', 'ziglang', 'cc']
    raise Error('install Clang, Zig, or the ziglang Python package')


def task_plan(task, tasks, parents=()):
    if task in parents:
        raise Error('task cycle: ' + ' -> '.join((*parents, task)))
    if task in ('build', 'execute', 'clean'):
        return [task]
    if task not in tasks:
        raise Error(f'unknown task: {task}')
    steps = tasks[task]
    if not isinstance(steps, list):
        raise Error(f'tasks.{task} must be a list')
    plan = []
    for step in steps:
        if not isinstance(step, str) or not step.startswith('task.'):
            raise Error(f'invalid task reference: {step!r}')
        plan.extend(task_plan(step[5:], tasks, (*parents, task)))
    return plan


def local_path(*parts):
    root = Path.cwd()
    path = root.joinpath(*parts)
    if path.resolve() != root.resolve().joinpath(*parts):
        raise Error(f'refusing redirected project path: {path}')
    return path


def create_project(parent, name):
    root = Path(parent) / component(name, 'project name')
    if root.exists():
        raise Error(f'project folder already exists: {root}')
    with tempfile.TemporaryDirectory(dir=parent) as staging:
        project_dir = Path(staging) / 'project'
        (project_dir / 'src').mkdir(parents=True)
        (project_dir / 'src/main.ion').write_text('i32 main() {\n    return 0\n}\n', encoding='utf-8')
        config = {'name': name, 'entry': 'src/main.ion'}
        (project_dir / 'ion.json').write_text(json.dumps(config, indent=2) + '\n', encoding='utf-8')
        project_dir.rename(root)
    return root


def init_project():
    try:
        from tkinter import Tk, TclError, filedialog, simpledialog
    except ImportError as err:
        raise Error('ion init requires tkinter') from err
    try:
        window = Tk()
    except TclError as err:
        raise Error(f'cannot open project wizard: {err}') from err
    try:
        window.withdraw()
        parent = filedialog.askdirectory(parent=window, title='Choose parent folder', mustexist=True)
        if parent:
            name = simpledialog.askstring('New ION project', 'Project name', parent=window)
            if name is not None:
                print(create_project(parent, name.strip()))
    finally:
        window.destroy()
    return 0


def project(args):
    if args.task == 'init':
        return init_project()
    config = mapping(json.loads(Path('ion.json').read_text(encoding='utf-8-sig')), 'ion.json')
    tasks = {'run': ['task.build', 'task.execute']}
    tasks.update(mapping(config.get('tasks', {}), 'tasks'))
    if tasks.keys() & {'build', 'execute', 'clean'}:
        raise Error('build, execute and clean are built-in tasks')
    plan = task_plan(args.task, tasks)
    cache = local_path('.ion', 'cache')
    cc = None
    for step in plan:
        if step == 'clean':
            if cache.exists():
                shutil.rmtree(cache)
            continue
        if cc is None:
            profiles = {'debug': {}, 'release': {}}
            profiles.update(mapping(config.get('profiles', {}), 'profiles'))
            profile = component(args.profile, 'profile')
            if profile not in profiles:
                raise Error(f'unknown profile: {profile}')
            settings = mapping(profiles[profile], f'profiles.{profile}')
            opt = settings.get('optimization', 2 if profile == 'release' else 0)
            if type(opt) is not int or opt not in range(4):
                raise Error('optimization must be an integer from 0 to 3')
            target = args.target or settings.get('target', config.get('target'))
            cc = toolchain()
            native = target is None
            if native:
                target = subprocess.check_output([*cc, '-dumpmachine'], text=True).strip()
            component(target, 'target')
            if '64' not in target.split('-')[0] and not target.startswith('s390x-'):
                raise Error('the current ION runtime requires a 64-bit target')
            name = component(config.get('name', Path.cwd().name), 'project name')
            suffix = '.exe' if 'windows' in target or 'mingw' in target else ''
            if config.get('kind') == 'lib':
                suffix = '.lib' if 'msvc' in target else '.a'
            binary = local_path('build', target, profile, name + suffix)
        if step == 'execute':
            if config.get('kind') == 'lib':
                raise Error('cannot execute a library')
            code = subprocess.run([str(binary)]).returncode
            if code:
                return code
            continue
        flags = [] if native else ['-target', target]
        flags.extend([f'-O{opt}', '-Wno-override-module'])
        build_packages(config, cc, flags, target, binary, cache)
        print(binary.relative_to(Path.cwd()), flush=True)
    return 0


def main():
    argv = sys.argv[1:]
    if argv[:1] == ['build']:
        parser = argparse.ArgumentParser(prog=f'{Path(sys.argv[0]).name} build', description='Build an ION project',
                                         allow_abbrev=False)
        parser.add_argument('--profile', default='debug')
        parser.add_argument('--target')
        args = parser.parse_args(argv[1:])
        args.task = 'build'
    else:
        parser = argparse.ArgumentParser(description='Run an ION project task', epilog='Use build --help for build options.')
        parser.add_argument('task', help='a built-in command or project task')
        parser.set_defaults(profile='debug', target=None)
        args = parser.parse_args(argv)
    try:
        return project(args)
    except subprocess.CalledProcessError as err:
        return err.returncode
    except (Error, OSError, UnicodeError, json.JSONDecodeError) as err:
        print(f'ion: {err}', file=sys.stderr)
        return 1


