"""Mark VM resource exceptions as terminal for the lifetime of a native.run task."""
from pathlib import Path
import sys

source, output = map(Path, sys.argv[1:])
text = source.read_text(encoding="utf-8")
for original, replacement in (
    ('        JS_ThrowInternalError(ctx, "out of memory");',
     '        JS_ThrowInternalError(ctx, "out of memory");\n'
     '        JS_SetUncatchableError(ctx, rt->current_exception);'),
    ('    return JS_ThrowRangeError(ctx, "Maximum call stack size exceeded");',
     '    JS_ThrowRangeError(ctx, "Maximum call stack size exceeded");\n'
     '    JS_SetUncatchableError(ctx, ctx->rt->current_exception);\n'
     '    return JS_EXCEPTION;'),
):
    if text.count(original) != 1:
        raise ValueError("Review the QuickJS resource-exception paths before updating the engine")
    text = text.replace(original, replacement)
output.write_bytes(text.encode("utf-8"))
