#pragma once

#include <cstddef>
#include <functional>
#include <string>
#include <vector>

#include "InputEngine.h"

namespace MacishType::Windows {

// Appends the `rows` and `next` fields of a lookup reply (PipeProtocol.h)
// to `json`: the rows of `characters` from index `from` on, until `json`
// would grow past `limit` bytes or `timeUp` says so, and where the rest
// starts. Every reply moves on by a row at least; one that does not fit by
// itself loses its last codes.
void AppendLookupRows(
    std::string &json, const std::vector<std::string> &characters, size_t from,
    const std::function<std::vector<ReverseCode>(const std::string &)> &codesOf,
    size_t limit, const std::function<bool()> &timeUp);

} // namespace MacishType::Windows
