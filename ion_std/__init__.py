"""Compiler bindings for ION's bundled native standard library."""
# Native name, parameter types, return type. result<T> uses an output pointer.
NATIVE_CALLS = {
    'std.list.new': ('ion_list_new', (), 'strings'),
    'std.list.len': ('ion_list_len', ('strings',), 'u64'),
    'std.list.push': ('ion_list_push', ('strings', 'string'), None),
    'std.list.pop': ('ion_list_pop', ('strings',), 'result<string>'),
    'std.list.get': ('ion_list_get', ('strings', 'u64'), 'result<string>'),
    'std.list.join': ('ion_list_join', ('strings', 'string'), 'string'),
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
    'std.str.len': ('ion_len', ('string',), 'u64'),
    'std.str.byte_len': ('ion_byte_len', ('string',), 'u64'),
    'std.str.byte_at': ('ion_byte_at', ('string', 'u64'), 'i32'),
    'std.str.slice': ('ion_slice', ('string', 'u64', 'u64'), 'result<string>'),
    'std.io.read_line': ('ion_read_line', (), 'result<string>'),
}
MODULES = {'io': ('print', 'println'), 'math': ('abs', 'min', 'max', 'sqrt', 'floor', 'ceil')}
for symbol in NATIVE_CALLS:
    _, module, name = symbol.split('.')
    MODULES[module] = (*MODULES.get(module, ()), name)

DECLARATIONS = """
declare ptr @ion_list_new()
declare i64 @ion_list_len(ptr)
declare void @ion_list_push(ptr, ptr)
declare void @ion_list_pop(ptr, ptr)
declare void @ion_list_get(ptr, ptr, i64)
declare ptr @ion_list_join(ptr, ptr)
declare void @ion_init_args(i32, ptr)
declare ptr @ion_args()
declare i32 @ion_windows()
declare void @ion_run(ptr, ptr)
declare void @ion_run_input(ptr, ptr, ptr)
declare ptr @ion_mark()
declare void @ion_reset(ptr)
declare void @ion_refs(ptr, i64, i64, i64, i32)
declare ptr @ion_concat(ptr, ptr)
declare i32 @ion_compare(ptr, ptr)
declare i64 @ion_len(ptr)
declare i64 @ion_byte_len(ptr)
declare i32 @ion_byte_at(ptr, i64)
declare void @ion_from_scalar(ptr, i32)
declare void @ion_slice(ptr, ptr, i64, i64)
declare void @ion_print_text(ptr)
declare void @ion_print_bool(i32)
declare void @ion_print_i(i64)
declare void @ion_print_u(i64)
declare void @ion_print_f(double, i32)
declare void @ion_newline()
declare void @ion_canonical(ptr, ptr)
declare void @ion_read(ptr, ptr)
declare void @ion_read_line(ptr)
declare void @ion_temp_text(ptr, ptr)
declare void @ion_write(ptr, ptr, ptr)
declare void @ion_append(ptr, ptr, ptr)
"""

