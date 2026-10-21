#pragma once
// The kinds of transfer the engine knows, as one std::variant (see the Transfer concept).
#include <variant>

#include "fdl/engine/HlsTransfer.hpp"
#include "fdl/engine/SegmentedTransfer.hpp"
#include "fdl/engine/Transfer.hpp"

namespace fdl {

static_assert(Transfer<SegmentedTransfer>);
static_assert(Transfer<HlsTransfer>);

// A struct, not an alias, so it can be forward-declared; std::visit works on it.
struct AnyTransfer : std::variant<SegmentedTransfer, HlsTransfer> {
    using variant::variant;
};

// Puts the transfer for `task.req.protocol` into `task.transfer`: "hls" -> HlsTransfer,
// else SegmentedTransfer.
void makeTransfer(Task& task, TransferContext& ctx);

}  // namespace fdl
