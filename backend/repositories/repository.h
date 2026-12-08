#pragma once

#include <chrono>
#include <cstdint>

namespace repository
{
using AccountId = uint64_t;
using Timestamp = std::chrono::system_clock::time_point;

}  // namespace repository
