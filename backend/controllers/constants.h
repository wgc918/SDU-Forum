#pragma once

#include <cstddef>

constexpr std::size_t kAdminIdLength   = 8;
constexpr std::size_t kPasswordLength  = 8;
constexpr std::size_t kUserIdLength    = 12;
constexpr std::size_t kReasonMaxLength = 255;
constexpr int         kDefaultPageSize = 20;
constexpr int         kMaxPageSize     = 100;
/// 永久封禁的时间单位标记
constexpr int kPermanentTimeType = 0xFFFF;