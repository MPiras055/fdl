#include "fdl/engine/Transfers.hpp"

#include "fdl/engine/Task.hpp"

namespace fdl {

void makeTransfer(Task& task, TransferContext& ctx) {
    if (task.req.protocol == "hls") task.transfer.emplace(std::in_place_type<HlsTransfer>, task, ctx);
    else task.transfer.emplace(std::in_place_type<SegmentedTransfer>, task, ctx);
}

}  // namespace fdl
