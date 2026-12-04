"""Compiler bindings for ION's bundled native standard library."""
# Native name, parameter types, return type. result<T> uses an output pointer.
NATIVE_CALLS = {
    'std.process.args': ('ion_args', (), 'strings'),
    'std.process.windows': ('ion_windows', (), 'bool'),
    'std.process.run_input': ('ion_run_input', ('strings', 'string'), 'result<i32>'),
    'std.process.run': ('ion_run', ('strings',), 'result<i32>'),
    'std.fs.canonical': ('ion_canonical', ('string',), 'result<string>'),
    'std.fs.read_text': ('ion_read', ('string',), 'result<string>'),
    'std.fs.write_text': ('ion_write', ('string', 'string'), 'result<void>'),
    'std.fs.append_text': ('ion_append', ('string', 'string'), 'result<void>'),
    'std.fs.temp_text': ('ion_temp_text', ('string',), 'result<string>'),
    'std.str.from_scalar': ('ion_from_scalar', ('i32',), 'result<string>'),
    'std.str.contains': ('ion_contains', ('string', 'string'), 'bool'),
    'std.str.starts_with': ('ion_starts_with', ('string', 'string'), 'bool'),
    'std.str.ends_with': ('ion_ends_with', ('string', 'string'), 'bool'),
    'std.str.len': ('ion_len', ('string',), 'u64'),
    'std.str.byte_len': ('ion_byte_len', ('string',), 'u64'),
    'std.str.byte_at': ('ion_byte_at', ('string', 'u64'), 'i32'),
    'std.str.slice': ('ion_slice', ('string', 'u64', 'u64'), 'result<string>'),
    'std.io.read_line': ('ion_read_line', (), 'result<string>'),

    'std.fs.exists': ('ion_fs_exists', ('string',), 'result<bool>'),
    'std.fs.is_file': ('ion_fs_is_file', ('string',), 'result<bool>'),
    'std.fs.is_dir': ('ion_fs_is_dir', ('string',), 'result<bool>'),
    'std.fs.size': ('ion_fs_size', ('string',), 'result<u64>'),
    'std.fs.mkdir': ('ion_fs_mkdir', ('string',), 'result<void>'),
    'std.fs.mkdir_all': ('ion_fs_mkdir_all', ('string',), 'result<void>'),
    'std.fs.rmdir': ('ion_fs_rmdir', ('string',), 'result<void>'),
    'std.fs.remove_file': ('ion_fs_remove_file', ('string',), 'result<void>'),
    'std.fs.rename': ('ion_fs_rename', ('string', 'string'), 'result<void>'),
    'std.fs.list_dir': ('ion_fs_list_dir', ('string',), 'result<arrays<string>>'),
    'std.fs.read_bytes': ('ion_fs_read_bytes', ('string',), 'result<arrays<u8>>'),
    'std.fs.write_bytes': ('ion_fs_write_bytes', ('string', 'arrays<u8>'), 'result<void>'),
    'std.fs.append_bytes': ('ion_fs_append_bytes', ('string', 'arrays<u8>'), 'result<void>'),
    'std.process.cwd': ('ion_process_cwd', (), 'result<string>'),
    'std.process.chdir': ('ion_process_chdir', ('string',), 'result<void>'),
    'std.process.pid': ('ion_process_pid', (), 'u64'),
    'std.process.executable': ('ion_process_executable', (), 'result<string>'),
    'std.env.get': ('ion_env_get', ('string',), 'result<string>'),
    'std.env.set': ('ion_env_set', ('string', 'string'), 'result<void>'),
    'std.env.unset': ('ion_env_unset', ('string',), 'result<void>'),
    'std.os.platform': ('ion_os_platform', (), 'string'),
    'std.os.arch': ('ion_os_arch', (), 'string'),
    'std.os.cpu_count': ('ion_os_cpu_count', (), 'u64'),
    'std.os.hostname': ('ion_os_hostname', (), 'result<string>'),
    'std.path.separator': ('ion_path_separator', (), 'string'),
    'std.path.join': ('ion_path_join', ('string', 'string'), 'string'),
    'std.path.basename': ('ion_path_basename', ('string',), 'string'),
    'std.path.parent': ('ion_path_parent', ('string',), 'string'),
    'std.path.extension': ('ion_path_extension', ('string',), 'string'),
    'std.time.unix_ms': ('ion_time_unix_ms', (), 'result<i64>'),
    'std.time.monotonic_ns': ('ion_time_monotonic_ns', (), 'result<u64>'),
    'std.time.sleep_ms': ('ion_time_sleep_ms', ('u64',), 'result<void>'),
    'std.io.flush': ('ion_io_flush', (), 'result<void>'),
    'std.io.write_error': ('ion_io_write_error', ('string',), 'result<void>'),
    'std.io.is_terminal': ('ion_io_is_terminal', ('i32',), 'bool'),
}

MATH_FUNCTIONS = {
    **dict.fromkeys('sqrt cbrt exp exp2 expm1 log log2 log10 log1p sin cos tan asin acos atan '
                    'sinh cosh tanh asinh acosh atanh floor ceil trunc round erf erfc tgamma lgamma'.split(), 1),
    **dict.fromkeys('pow hypot atan2 fmod remainder copysign fdim nextafter'.split(), 2),
    'fma': 3,
}
MATH_CONSTANTS = {'pi': '3.141592653589793', 'tau': '6.283185307179586', 'e': '2.718281828459045'}
MATH_PREDICATES = ('is_nan', 'is_inf', 'is_finite', 'sign_bit')
COLLECTION_MODULES = {
    'array': ('new', 'len', 'clear', 'get', 'set', 'insert', 'remove', 'push', 'pop', 'join'),
    'stack': ('new', 'len', 'clear', 'peek', 'push', 'pop'),
    'heap': ('new', 'len', 'clear', 'peek', 'push', 'pop'),
    'map': ('new', 'len', 'clear', 'get', 'set', 'has', 'remove'),
}
COLLECTION_TYPES = {module + 's': module for module in COLLECTION_MODULES}
MODULES = {
    'io': ('print', 'println'),
    'math': ('abs', 'min', 'max', 'clamp', *MATH_FUNCTIONS, *MATH_CONSTANTS, *MATH_PREDICATES),
    **COLLECTION_MODULES,
}
for symbol in NATIVE_CALLS:
    _, module, name = symbol.split('.')
    MODULES[module] = (*MODULES.get(module, ()), name)

DECLARATIONS = """
declare ptr @ion_collection_new(i32, i32)
declare i64 @ion_collection_len(ptr)
declare void @ion_collection_clear(ptr)
declare void @ion_collection_push(ptr, i64, i32)
declare void @ion_collection_get(ptr, ptr, i64)
declare void @ion_collection_set(ptr, ptr, i64, i64)
declare void @ion_collection_insert(ptr, ptr, i64, i64)
declare void @ion_collection_remove(ptr, ptr, i64)
declare void @ion_collection_pop(ptr, ptr, i32)
declare void @ion_collection_peek(ptr, ptr, i32)
declare ptr @ion_array_join(ptr, ptr)
declare void @ion_map_get(ptr, ptr, i64)
declare void @ion_map_set(ptr, i64, i64)
declare i32 @ion_map_has(ptr, i64)
declare i32 @ion_map_remove(ptr, i64)
declare i32 @ion_math_is_nan(double)
declare i32 @ion_math_is_inf(double)
declare i32 @ion_math_is_finite(double)
declare i32 @ion_math_sign_bit(double)
declare void @ion_init_args(i32, ptr)
declare ptr @ion_mark()
declare void @ion_reset(ptr)
declare void @ion_refs(ptr, i64, i64, i64, i32)
declare ptr @ion_concat(ptr, ptr)
declare i32 @ion_compare(ptr, ptr)
declare void @ion_print_text(ptr)
declare void @ion_print_bool(i32)
declare void @ion_print_i(i64)
declare void @ion_print_u(i64)
declare void @ion_print_f(double, i32)
declare void @ion_newline()
"""


_NATIVE_TYPES = {'string': 'ptr', 'strings': 'ptr', 'arrays<u8>': 'ptr',
                 'i32': 'i32', 'u64': 'i64', 'bool': 'i32'}
for native, params, result in NATIVE_CALLS.values():
    args = [_NATIVE_TYPES[kind] for kind in params]
    if result and result.startswith('result<'):
        args.insert(0, 'ptr')
        native_result = 'void'
    else:
        native_result = _NATIVE_TYPES[result] if result else "void"
    DECLARATIONS += f'declare {native_result} @{native}({", ".join(args)})\n'
