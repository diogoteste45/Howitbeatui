/** ReXGlue PPC compatibility umbrella for Renut. */
#pragma once
#include <rex/hook.h>
#include <rex/types.h>
#include <rex/ppc/context.h>
#include <rex/ppc/function.h>
using rex::ppc::FindPPCFuncByName;
using rex::ppc::GetPPCFuncRegistry;
using rex::ppc::GuestToHostFunction;
using rex::ppc::HostToGuestFunction;
using rex::ppc::ImportFunction;
