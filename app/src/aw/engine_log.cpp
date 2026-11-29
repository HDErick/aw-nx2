// aw-nx (2026-11-29): the title's own reasons in our log, grafted from aw-nx's runtime/engine_log.cpp (the earlier
// runtime; addresses from its runtime/title.h, block AW_TITLE, the campaign's default.xex, XDK 2.0.21256).
//
// The engine funnels its failures through Com_Error(code, format, ...), which formats and leaves by longjmp, and the
// menus' Lua (Havok Script) through luaL_error(state, format, ...). Both are printf-style, so hooking them turns "the
// title relaunched itself" into the sentence the title gave. Always logged: each is rare and each is the diagnosis.
//
// A function hooked here must be listed by its address in a source of the port before post_codegen.py runs: the
// post-codegen passes read these names (tools/dead_ctx_defs.py, hooked_names) and keep calls of them whole.
#include <bit>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>

#include <rex/hook.h>
#include <rex/logging.h>
#include <rex/ppc.h>

namespace {

// PowerPC passes the first eight integer arguments in r3..r10, so a format with up to six variable arguments after
// (first, format) needs no guest stack walking. Further ones are on the stack and are not rendered.
struct Args {
  const PPCContext& ctx;
  int next = 5;  // r5 is the first variable argument
  uint64_t Next() {
    switch (next++) {
      case 5: return ctx.r5.u64;
      case 6: return ctx.r6.u64;
      case 7: return ctx.r7.u64;
      case 8: return ctx.r8.u64;
      case 9: return ctx.r9.u64;
      case 10: return ctx.r10.u64;
      default: return 0;
    }
  }
  bool Exhausted() const { return next > 10; }
};

// A guest string, bounded: a wrong pointer must not take the log down with it.
std::string GuestText(const uint8_t* base, uint32_t address, size_t limit = 1024) {
  if (address < 0x10000) return "(null)";
  const char* s = reinterpret_cast<const char*>(base + address);
  return std::string(s, strnlen(s, limit));
}

std::string Format(const PPCContext& ctx, const uint8_t* base, uint32_t format_address) {
  if (format_address < 0x10000) return "(null format)";
  const std::string format = GuestText(base, format_address, 4096);
  Args args{ctx};
  std::string out;
  char scratch[64];
  for (const char* p = format.c_str(); *p; ++p) {
    if (*p != '%') {
      out += *p;
      continue;
    }
    ++p;
    if (*p == '%') {
      out += '%';
      continue;
    }
    while (*p && !std::strchr("diuxXcsfgeEp", *p)) ++p;  // flags, width and precision are not rendered
    if (!*p) break;
    if (args.Exhausted()) {
      out += "<argument on the stack>";
      continue;
    }
    const uint64_t raw = args.Next();
    const uint32_t v = uint32_t(raw);
    switch (*p) {
      case 's': out += GuestText(base, v); break;
      case 'c': out += char(v); break;
      case 'd':
      case 'i': std::snprintf(scratch, sizeof scratch, "%d", int32_t(v)); out += scratch; break;
      case 'u': std::snprintf(scratch, sizeof scratch, "%u", v); out += scratch; break;
      case 'x': std::snprintf(scratch, sizeof scratch, "%x", v); out += scratch; break;
      case 'X':
      case 'p': std::snprintf(scratch, sizeof scratch, "%X", v); out += scratch; break;
      // A variadic double travels whole in the next general register.
      default: std::snprintf(scratch, sizeof scratch, "%g", std::bit_cast<double>(raw)); out += scratch; break;
    }
  }
  while (!out.empty() && (out.back() == '\n' || out.back() == '\r')) out.pop_back();
  return out;
}

}  // namespace

// Com_Error(code, format, ...).
REX_EXTERN(__imp__sub_82417C20);
REX_HOOK_RAW(sub_82417C20) {
  REXLOG_ERROR("[aw] Com_Error({}) from {:08X}: {}", ctx.r3.u32, uint32_t(ctx.lr), Format(ctx, base, ctx.r4.u32));
  rex::FlushLogging();  // it leaves by longjmp, and a fatal one relaunches the title
  __imp__sub_82417C20(ctx, base);
}

// luaL_error(state, format, ...).
REX_EXTERN(__imp__sub_8214C1F0);
REX_HOOK_RAW(sub_8214C1F0) {
  REXLOG_ERROR("[aw] Lua error from {:08X}: {}", uint32_t(ctx.lr), Format(ctx, base, ctx.r4.u32));
  __imp__sub_8214C1F0(ctx, base);
}
