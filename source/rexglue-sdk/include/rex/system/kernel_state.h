#pragma once

// Compatibility bridge from Renut's legacy REX_KERNEL_MEMORY() accessor to the current
// ReXGlue process TitleRuntime / GuestAddressSpace API.
#include <rex/kernel/heap.h>
#include <rex/kernel/guest_memory.h>
#include <rex/kernel/title_runtime.h>
#include <rex/kernel/thread_state.h>
#include <rex/kernel/memory_view.h>

namespace rex::system {

class KernelMemoryAdapter {
 public:
  void Bind(rex::kernel::GuestAddressSpace* memory) { memory_ = memory; }
  void BindView(const rex::kernel::MemoryView* view) { view_ = view; }

  rex::u8* virtual_membase() const { return memory_ ? memory_->GetVirtualMembase() : (view_ ? view_->GetVirtualMembase() : nullptr); }
  rex::u8* physical_membase() const { return memory_ ? memory_->GetPhysicalMembase() : (view_ ? view_->GetPhysicalMembase() : nullptr); }

  template <typename T = rex::u8*>
  T TranslateVirtual(rex::u32 address) const {
    return memory_ ? memory_->TranslateVirtual<T>(address) : (view_ ? view_->TranslateVirtual<T>(address) : nullptr);
  }
  template <typename T = rex::u8*>
  T TranslatePhysical(rex::u32 address) const {
    return memory_ ? memory_->TranslatePhysical<T>(address) : nullptr;
  }

  rex::u32 HostToGuestVirtual(const void* host) const {
    return memory_ ? memory_->HostToGuestVirtual(host) : (view_ ? view_->HostToGuestVirtual(host) : 0);
  }
  rex::kernel::BaseHeap* LookupHeapByType(bool physical, rex::u32 page_size) const {
    return memory_ ? memory_->LookupHeapByType(physical, page_size) : nullptr;
  }

 private:
  rex::kernel::GuestAddressSpace* memory_ = nullptr;
  const rex::kernel::MemoryView* view_ = nullptr;
};

inline KernelMemoryAdapter* GetKernelMemoryAdapter() {
  static thread_local KernelMemoryAdapter adapter;
  auto* thread = rex::kernel::ThreadState::Get();
  if (thread && thread->GetAddressSpace()) {
    adapter.Bind(thread->GetAddressSpace());
    adapter.BindView(nullptr);
  } else {
    auto* runtime = rex::kernel::GetProcessRuntime();
    if (runtime) {
      static thread_local rex::kernel::MemoryView view = runtime->GetGuestMemory().GetView();
      adapter.Bind(nullptr);
      adapter.BindView(&view);
    } else {
      adapter.Bind(nullptr);
      adapter.BindView(nullptr);
    }
  }
  return &adapter;
}

}  // namespace rex::system

namespace rex::memory {
using Memory = ::rex::system::KernelMemoryAdapter;
}

#ifndef REX_KERNEL_MEMORY
#define REX_KERNEL_MEMORY() (::rex::system::GetKernelMemoryAdapter())
#endif
