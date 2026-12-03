"""Compiler bindings for ION's bundled native standard library."""
MODULES = {'io': ('print', 'println', 'read_line'), 'fs': ('read_text', 'write_text'),
           'str': ('len',), 'math': ('abs', 'min', 'max', 'sqrt', 'floor', 'ceil')}

DECLARATIONS = """
declare ptr @ion_mark()
declare void @ion_reset(ptr)
declare void @ion_refs(ptr, i64, i64, i64, i32)
declare ptr @ion_concat(ptr, ptr)
declare i32 @ion_compare(ptr, ptr)
declare i64 @ion_len(ptr)
declare void @ion_print_text(ptr)
declare void @ion_print_bool(i32)
declare void @ion_print_i(i64)
declare void @ion_print_u(i64)
declare void @ion_print_f(double, i32)
declare void @ion_newline()
declare void @ion_read(ptr, ptr)
declare void @ion_write(ptr, ptr, ptr)
"""

