#pragma once
// Turns the engine's terse failure strings ("cannot rename: No such file or directory") into
// something a person can act on, and says what a retry can do about it.
#include <string>

namespace fdl {

struct ErrorExplained {
    std::string text;       // what happened and what to do, in plain words
    bool restart = false;   // the partial data can't be trusted: only a fresh start (confirmed first) helps
    bool dead = false;      // not recoverable here (e.g. the stream links expired for good): don't offer retry
};

ErrorExplained explainError(const std::string& raw);

}  // namespace fdl
