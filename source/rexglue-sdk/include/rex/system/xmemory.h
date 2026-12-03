#pragma once

#include <rex/system/kernel_state.h>

namespace rex::memory {
using BaseHeap = ::rex::kernel::BaseHeap;
inline constexpr rex::u32 kMemoryAllocationReserve = ::rex::kernel::kMemoryAllocationReserve;
inline constexpr rex::u32 kMemoryAllocationCommit = ::rex::kernel::kMemoryAllocationCommit;
inline constexpr rex::u32 kMemoryAllocationTitle = ::rex::kernel::kMemoryAllocationTitle;
inline constexpr rex::u32 kMemoryProtectRead = ::rex::kernel::kMemoryProtectRead;
inline constexpr rex::u32 kMemoryProtectWrite = ::rex::kernel::kMemoryProtectWrite;
inline constexpr rex::u32 kMemoryProtectNoCache = ::rex::kernel::kMemoryProtectNoCache;
inline constexpr rex::u32 kMemoryProtectWriteCombine = ::rex::kernel::kMemoryProtectWriteCombine;
inline constexpr rex::u32 kMemoryProtectNoAccess = ::rex::kernel::kMemoryProtectNoAccess;
}  // namespace rex::memory
