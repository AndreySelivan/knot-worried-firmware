#pragma once
// Test shim, not a copy: the 3.6.1 log (namespace ylog renamed to ylog361 by the including test) works on the same
// SegmentStore interface as the current one (identical in 3.5.14 .. 3.6.2), so both firmwares share one store.
#include "core/seg_store.h"
#pragma push_macro("ylog")
#undef ylog
namespace ylog361 {
using SegmentStore = ::ylog::SegmentStore;
}
#pragma pop_macro("ylog")
