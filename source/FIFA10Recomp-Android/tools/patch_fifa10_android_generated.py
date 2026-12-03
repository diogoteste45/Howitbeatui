#!/usr/bin/env python3
"""Apply Android-safe cleanup guards to generated FIFA 10 ReXGlue code."""
from pathlib import Path
import sys

root = Path(sys.argv[1])
patches = {
    "fifa_rexglue_recomp.2.cpp": (
        "sub_8206D1A0",
        '''\t// lwz r11,80(r3)\n\tctx.r11.u64 = REX_LOAD_U32(ctx.r3.u32 + 80);\n\t// mr r31,r3\n\tctx.r31.u64 = ctx.r3.u64;\n\t// lwz r3,4(r11)\n\tctx.r3.u64 = REX_LOAD_U32(ctx.r11.u32 + 4);\n\t// bl 0x820f9cb8\n\tctx.lr = 0x8206D1C0;\n\tsub_820F9CB8(ctx, base);\n\t// lwz r11,76(r31)\n\tctx.r11.u64 = REX_LOAD_U32(ctx.r31.u32 + 76);\n\t// lwz r3,4(r11)\n\tctx.r3.u64 = REX_LOAD_U32(ctx.r11.u32 + 4);\n\t// bl 0x820f9cf0\n\tctx.lr = 0x8206D1CC;\n\tsub_820F9CF0(ctx, base);''',
        '''\t// Event handles may be absent when startup exits before initialization.\n\tctx.r11.u64 = REX_LOAD_U32(ctx.r3.u32 + 80);\n\tctx.r31.u64 = ctx.r3.u64;\n\tif (ctx.r11.u32 != 0) {\n\t  ctx.r3.u64 = REX_LOAD_U32(ctx.r11.u32 + 4);\n\t  ctx.lr = 0x8206D1C0;\n\t  sub_820F9CB8(ctx, base);\n\t}\n\tctx.r11.u64 = REX_LOAD_U32(ctx.r31.u32 + 76);\n\tif (ctx.r11.u32 != 0) {\n\t  ctx.r3.u64 = REX_LOAD_U32(ctx.r11.u32 + 4);\n\t  ctx.lr = 0x8206D1CC;\n\t  sub_820F9CF0(ctx, base);\n\t}'''),
    "fifa_rexglue_recomp.3.cpp": (
        "sub_8206D1E0",
        '''\t// lwz r11,76(r3)\n\tctx.r11.u64 = REX_LOAD_U32(ctx.r3.u32 + 76);\n\t// mr r31,r3\n\tctx.r31.u64 = ctx.r3.u64;\n\t// lwz r3,4(r11)\n\tctx.r3.u64 = REX_LOAD_U32(ctx.r11.u32 + 4);\n\t// bl 0x820f9cb8\n\tctx.lr = 0x8206D200;\n\tsub_820F9CB8(ctx, base);\n\t// lwz r11,80(r31)\n\tctx.r11.u64 = REX_LOAD_U32(ctx.r31.u32 + 80);\n\t// lwz r3,4(r11)\n\tctx.r3.u64 = REX_LOAD_U32(ctx.r11.u32 + 4);\n\t// bl 0x820f9cf0\n\tctx.lr = 0x8206D20C;\n\tsub_820F9CF0(ctx, base);''',
        '''\t// Event handles may be absent when startup exits before initialization.\n\tctx.r11.u64 = REX_LOAD_U32(ctx.r3.u32 + 76);\n\tctx.r31.u64 = ctx.r3.u64;\n\tif (ctx.r11.u32 != 0) {\n\t  ctx.r3.u64 = REX_LOAD_U32(ctx.r11.u32 + 4);\n\t  ctx.lr = 0x8206D200;\n\t  sub_820F9CB8(ctx, base);\n\t}\n\tctx.r11.u64 = REX_LOAD_U32(ctx.r31.u32 + 80);\n\tif (ctx.r11.u32 != 0) {\n\t  ctx.r3.u64 = REX_LOAD_U32(ctx.r11.u32 + 4);\n\t  ctx.lr = 0x8206D20C;\n\t  sub_820F9CF0(ctx, base);\n\t}'''),
}
marker = "// Event handles may be absent when startup exits before initialization."
for filename, (symbol, old, new) in patches.items():
    path = root / filename
    source = path.read_text()
    start = source.find(f"DEFINE_REX_FUNC({symbol})")
    if start < 0:
        raise SystemExit(f"Missing generated function {symbol} in {path}")
    end = source.find("\nDEFINE_REX_FUNC(", start + 1)
    body = source[start:end if end >= 0 else len(source)]
    if marker in body or "Event handles are optional until the owning worker initializes them." in body:
        print(f"Already patched: {symbol}")
        continue
    if old not in body:
        raise SystemExit(f"Unexpected generated body for {symbol}; refusing unsafe patch")
    body = body.replace(old, new, 1)
    source = source[:start] + body + source[end if end >= 0 else len(source):]
    path.write_text(source)
    print(f"Patched: {symbol}")
