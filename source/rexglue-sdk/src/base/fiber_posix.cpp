#if defined(__APPLE__) && !defined(_XOPEN_SOURCE)
// Darwin exposes ucontext only with a feature level set before <ucontext.h>.
#define _XOPEN_SOURCE 700
#endif

#include <rex/platform.h>
#if REX_PLATFORM_LINUX || REX_PLATFORM_MAC

#include <rex/platform/thread.h>

#if defined(__APPLE__)
#pragma clang diagnostic ignored "-Wdeprecated-declarations"  // Darwin deprecates the ucontext API
#endif

#include <cassert>
#include <cstdlib>
#include <memory>

#if REX_PLATFORM_ANDROID
// Bionic has no getcontext/makecontext/swapcontext. Switch only the AArch64
// callee-saved registers required by AAPCS64; x18 is left to the platform.
extern "C" void rex_fiber_swap(void* from, const void* to);
asm(R"(
    .text
    .p2align 2
    .globl rex_fiber_swap
    .type rex_fiber_swap, %function
rex_fiber_swap:
    stp x19, x20, [x0, #0]
    stp x21, x22, [x0, #16]
    stp x23, x24, [x0, #32]
    stp x25, x26, [x0, #48]
    stp x27, x28, [x0, #64]
    stp x29, x30, [x0, #80]
    mov x9, sp
    str x9, [x0, #96]
    stp d8, d9, [x0, #104]
    stp d10, d11, [x0, #120]
    stp d12, d13, [x0, #136]
    stp d14, d15, [x0, #152]
    ldp x19, x20, [x1, #0]
    ldp x21, x22, [x1, #16]
    ldp x23, x24, [x1, #32]
    ldp x25, x26, [x1, #48]
    ldp x27, x28, [x1, #64]
    ldp x29, x30, [x1, #80]
    ldr x9, [x1, #96]
    mov sp, x9
    ldp d8, d9, [x1, #104]
    ldp d10, d11, [x1, #120]
    ldp d12, d13, [x1, #136]
    ldp d14, d15, [x1, #152]
    ret
    .size rex_fiber_swap, .-rex_fiber_swap
)");
#endif

namespace rex::platform {

namespace {
thread_local Fiber* g_current_fiber = nullptr;
}  // namespace

Fiber* Fiber::GetCurrent() {
  return g_current_fiber;
}

Fiber* Fiber::ConvertCurrentThread() {
  auto f = std::make_unique<Fiber>();
#if REX_PLATFORM_ANDROID
  // The thread context is saved on its first SwitchTo.
#else
  if (getcontext(&f->context_) == -1) {
    return nullptr;
  }
#endif
  f->is_thread_fiber_ = true;
  g_current_fiber = f.get();
  return f.release();
}

Fiber* Fiber::Create(size_t stack_size, void (*entry)(void*), void* arg) {
  auto f = std::make_unique<Fiber>();
  f->entry_ = entry;
  f->arg_ = arg;
  f->stack_.resize(stack_size);
#if REX_PLATFORM_ANDROID
  const uintptr_t stack_top = reinterpret_cast<uintptr_t>(f->stack_.data() + f->stack_.size()) &
                              ~uintptr_t(15);
  f->context_.sp = stack_top;
  f->context_.x[10] = 0;  // x29: terminate frame-pointer chains.
  f->context_.x[11] = reinterpret_cast<u64>(&Fiber::Trampoline);  // x30: first ret target.
#else
  if (getcontext(&f->context_) == -1) {
    return nullptr;
  }
  f->context_.uc_stack.ss_sp = f->stack_.data();
  f->context_.uc_stack.ss_size = f->stack_.size();
  f->context_.uc_link = nullptr;
  makecontext(&f->context_, &Fiber::Trampoline, 0);
#endif
  return f.release();
}

/*static*/ void Fiber::Trampoline() {
  Fiber* f = g_current_fiber;
  f->entry_(f->arg_);
#if REX_PLATFORM_ANDROID
  std::abort();  // A fiber entry must switch away instead of returning.
#endif
}

void Fiber::SwitchTo(Fiber* target) {
  Fiber* from = g_current_fiber;
  g_current_fiber = target;
#if REX_PLATFORM_ANDROID
  rex_fiber_swap(&from->context_, &target->context_);
#else
  swapcontext(&from->context_, &target->context_);
#endif
}

void Fiber::Destroy() {
  if (is_thread_fiber_) {
    if (g_current_fiber == this) {
      g_current_fiber = nullptr;
    }
  } else {
    assert(this != g_current_fiber && "Destroy called on the currently running fiber");
  }
  delete this;
}

}  // namespace rex::platform

#endif  // REX_PLATFORM_LINUX || REX_PLATFORM_MAC
